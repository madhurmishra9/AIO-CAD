// SPDX-License-Identifier: GPL-3.0-or-later
// matgen — host tool that compiles AIO-CAD's Filament materials to .filamat packages.
//
// Why not `matc`? Filament's prebuilt Linux `matc` needs glibc 2.43 (newer than Ubuntu 24.04),
// but the prebuilt `libfilamat` static library does not. Building materials through the
// MaterialBuilder API with the *same* Filament release guarantees the package format matches
// the runtime. See docs/DECISIONS.md (ADR-006) and CLAUDE.md "Gotchas".
//
// Usage: matgen <output-dir>
#include <cstdio>
#include <cstdlib>
#include <string>

#include <filamat/MaterialBuilder.h>
#include <filamat/Package.h>
#include <filament/Engine.h>

using filamat::MaterialBuilder;

namespace {

bool write(const std::string& path, const filamat::Package& pkg) {
  FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return false;
  const size_t n = std::fwrite(pkg.getData(), 1, pkg.getSize(), f);
  std::fclose(f);
  return n == pkg.getSize();
}

MaterialBuilder& common(MaterialBuilder& b) {
  return b.platform(MaterialBuilder::Platform::ALL)
      .targetApi(MaterialBuilder::TargetApi::OPENGL)
      .targetApi(MaterialBuilder::TargetApi::VULKAN)
      .targetApi(MaterialBuilder::TargetApi::METAL)
      .optimization(MaterialBuilder::Optimization::PERFORMANCE);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::fprintf(stderr, "usage: %s <output-dir>\n", argv[0]);
    return 2;
  }
  const std::string out = argv[1];
  MaterialBuilder::init();
  // MaterialBuilder needs a JobSystem; the one owned by a NOOP-backend Engine is the supported way
  // to get it from the prebuilt package (utils/JobSystem.h is not shipped).
  filament::Engine* engine = filament::Engine::create(filament::Engine::Backend::NOOP);
  if (!engine) {
    std::fprintf(stderr, "matgen: could not create NOOP engine\n");
    return 1;
  }
  utils::JobSystem& js = engine->getJobSystem();
  int rc = 0;

  {  // Shaded faces of B-rep parts: lit by one sun + constant ambient.
    MaterialBuilder b;
    b.name("cad_lit")
        .shading(MaterialBuilder::Shading::LIT)
        .parameter("baseColor", MaterialBuilder::UniformType::FLOAT3)
        .material(R"GLSL(
void material(inout MaterialInputs material) {
    prepareMaterial(material);
    material.baseColor.rgb = materialParams.baseColor;
    material.roughness = 0.6;
    material.metallic = 0.0;
    material.reflectance = 0.4;
}
)GLSL");
    filamat::Package pkg = common(b).build(js);
    if (!pkg.isValid() || !write(out + "/cad_lit.filamat", pkg)) {
      std::fprintf(stderr, "matgen: cad_lit failed\n");
      rc = 1;
    }
  }
  {  // Glass in the plan's 3D preview: lit, translucent, both sides. The colour arrives
     // premultiplied by its alpha, as Filament's transparent blending expects.
    MaterialBuilder b;
    b.name("cad_glass")
        .shading(MaterialBuilder::Shading::LIT)
        .blending(MaterialBuilder::BlendingMode::TRANSPARENT)
        .doubleSided(true)
        .parameter("baseColor", MaterialBuilder::UniformType::FLOAT4)
        .material(R"GLSL(
void material(inout MaterialInputs material) {
    prepareMaterial(material);
    material.baseColor = materialParams.baseColor;
    material.roughness = 0.15;
    material.metallic = 0.0;
    material.reflectance = 0.5;
}
)GLSL");
    filamat::Package pkg = common(b).build(js);
    if (!pkg.isValid() || !write(out + "/cad_glass.filamat", pkg)) {
      std::fprintf(stderr, "matgen: cad_glass failed\n");
      rc = 1;
    }
  }
  {  // A plain colour (diagnostics: parts drawn unlit).
    MaterialBuilder b;
    b.name("cad_edge")
        .shading(MaterialBuilder::Shading::UNLIT)
        .parameter("color", MaterialBuilder::UniformType::FLOAT3)
        .material(R"GLSL(
void material(inout MaterialInputs material) {
    prepareMaterial(material);
    material.baseColor = vec4(materialParams.color, 1.0);
}
)GLSL");
    filamat::Package pkg = common(b).build(js);
    if (!pkg.isValid() || !write(out + "/cad_edge.filamat", pkg)) {
      std::fprintf(stderr, "matgen: cad_edge failed\n");
      rc = 1;
    }
  }

  {  // 2D drawing lines (ADR-007): screen-space wide lines with dash patterns.
    // Each segment is a quad of four vertices at its two endpoints (draw2d::LineVertex): the
    // vertex shader pushes each sideways by half the width in pixels and outwards by the same
    // (square caps). The fragment shader cuts dashes from the distance along the stroke.
    MaterialBuilder b;
    b.name("cad_line")
        .shading(MaterialBuilder::Shading::UNLIT)
        .blending(MaterialBuilder::BlendingMode::TRANSPARENT)
        .depthWrite(false)
        .depthCulling(false)
        .doubleSided(true)
        .require(MaterialBuilder::VertexAttribute::CUSTOM0)
        .variable(MaterialBuilder::Variable::CUSTOM0, "dash")
        .parameter("color", MaterialBuilder::UniformType::FLOAT4)        // linear, straight alpha
        .parameter("halfWidth", MaterialBuilder::UniformType::FLOAT)     // pixels
        .parameter("dashA", MaterialBuilder::UniformType::FLOAT4)        // pattern entries 0-3 (mm)
        .parameter("dashB", MaterialBuilder::UniformType::FLOAT4)        // entries 4-5, count, length
        .parameter("minRepeat", MaterialBuilder::UniformType::FLOAT)     // pixels; 0: dashes as they are
        .materialVertex(R"GLSL(
void materialVertex(inout MaterialVertexInputs material) {
    // mesh_custom0 = (other endpoint xy, side, distance along)
    vec4 other = getWorldFromModelMatrix() * vec4(mesh_custom0.xy, 0.0, 1.0);
    vec2 d = other.xy - material.worldPosition.xy;
    float len = length(d);
    vec2 dir = len > 0.0 ? d / len : vec2(1.0, 0.0);
    vec2 n = vec2(-dir.y, dir.x);
    // World units per pixel of the orthographic view.
    float wpp = 2.0 / (abs(getClipFromWorldMatrix()[0][0]) * getResolution().x);
    // Half a pixel more on each side for anti-aliasing: coverage falls off over the last pixel.
    float hwpx = materialParams.halfWidth + 0.5;
    float hw = hwpx * wpp;
    material.worldPosition.xy += n * (mesh_custom0.z * hw) - dir * hw;
    // The signed distance from the centreline, for coverage, needs one frame for the whole quad,
    // but n flips at the far end (its direction is reversed). Orient by a strict order of the
    // two endpoints as stored, which both ends see identically.
    bool first = mesh_position.x < mesh_custom0.x || (mesh_position.x == mesh_custom0.x && mesh_position.y < mesh_custom0.y);
    material.dash = vec4(mesh_custom0.w, wpp, mesh_custom0.z * hwpx * (first ? 1.0 : -1.0), 0.0);
}
)GLSL")
        .material(R"GLSL(
void material(inout MaterialInputs material) {
    prepareMaterial(material);
    float count = materialParams.dashB.z;
    float total = materialParams.dashB.w;
    float wpp = variable_dash.y;
    // In a model, patterns too fine to see are doubled until they show (a building's dashes are
    // millimetres long); doubling keeps them still while zooming between two steps.
    float zoom = 1.0;
    if (count > 0.0 && total < materialParams.minRepeat * wpp) {
        zoom = exp2(ceil(log2(materialParams.minRepeat * wpp / total)));
        total *= zoom;
    }
    // Patterns smaller than a few pixels read as continuous lines.
    if (count > 0.0 && total > 4.0 * wpp) {
        float a = mod(variable_dash.x, total);
        float acc = 0.0;
        bool on = true;
        for (int i = 0; i < 6; ++i) {
            if (float(i) >= count) break;
            float e = i < 4 ? materialParams.dashA[i] : materialParams.dashB[i - 4];
            float l = e == 0.0 ? wpp : abs(e) * zoom;
            if (a < acc + l) {
                on = e >= 0.0;
                break;
            }
            acc += l;
        }
        if (!on) discard;
    }
    vec4 c = materialParams.color;
    float coverage = clamp(materialParams.halfWidth + 0.5 - abs(variable_dash.z), 0.0, 1.0);
    // Blending happens in linear light, where partial coverage of a dark line on light paper
    // looks too pale and thin lines seem dotted. This curve (exponent 1.5) matches sRGB-space blending for
    // dark-on-light closely (and errs bolder for light lines).
    float u = 1.0 - coverage;
    coverage = 1.0 - u * sqrt(u);
    float alpha = c.a * coverage;
    material.baseColor = vec4(c.rgb * alpha, alpha);
}
)GLSL");
    filamat::Package pkg = common(b).build(js);
    if (!pkg.isValid() || !write(out + "/cad_line.filamat", pkg)) {
      std::fprintf(stderr, "matgen: cad_line failed\n");
      rc = 1;
    }
  }

  {  // 2D fills (ADR-007 amendment): solid hatches, wall poché, tinted fine hatches. Triangles
     // in world mm, one colour per batch, blended under the lines.
    MaterialBuilder b;
    b.name("cad_fill")
        .shading(MaterialBuilder::Shading::UNLIT)
        .blending(MaterialBuilder::BlendingMode::TRANSPARENT)
        .depthWrite(false)
        .depthCulling(false)
        .doubleSided(true)
        .parameter("color", MaterialBuilder::UniformType::FLOAT4)  // linear, straight alpha
        .material(R"GLSL(
void material(inout MaterialInputs material) {
    prepareMaterial(material);
    vec4 c = materialParams.color;
    material.baseColor = vec4(c.rgb * c.a, c.a);
}
)GLSL");
    filamat::Package pkg = common(b).build(js);
    if (!pkg.isValid() || !write(out + "/cad_fill.filamat", pkg)) {
      std::fprintf(stderr, "matgen: cad_fill failed\n");
      rc = 1;
    }
  }

  {  // Pictures in the drawing (M6b), under its fills. The texture's colours are multiplied by their
     // alpha already, so that what lies under transparent pixels doesn't bleed into the smaller levels.
    MaterialBuilder b;
    b.name("cad_image")
        .shading(MaterialBuilder::Shading::UNLIT)
        .blending(MaterialBuilder::BlendingMode::TRANSPARENT)
        .depthWrite(false)
        .depthCulling(false)
        .doubleSided(true)
        .require(MaterialBuilder::VertexAttribute::CUSTOM0)
        .variable(MaterialBuilder::Variable::CUSTOM0, "place")
        .parameter("image", MaterialBuilder::SamplerType::SAMPLER_2D)
        .parameter("opacity", MaterialBuilder::UniformType::FLOAT)
        .materialVertex(R"GLSL(
void materialVertex(inout MaterialVertexInputs material) {
    material.place = vec4(mesh_custom0.xy, 0.0, 0.0);
}
)GLSL")
        .material(R"GLSL(
void material(inout MaterialInputs material) {
    prepareMaterial(material);
    material.baseColor = texture(materialParams_image, variable_place.xy) * materialParams.opacity;
}
)GLSL");
    filamat::Package pkg = common(b).build(js);
    if (!pkg.isValid() || !write(out + "/cad_image.filamat", pkg)) {
      std::fprintf(stderr, "matgen: cad_image failed\n");
      rc = 1;
    }
  }

  {  // Edges in 3D: lines a constant number of pixels wide, facing the camera.
    // Each segment is a quad of four vertices at its two endpoints: mesh_custom0 holds the other
    // endpoint and the side. Lines come a few pixels nearer to the eye along the line of sight, so
    // that the faces that meet there don't cover half of them.
    MaterialBuilder b;
    b.name("cad_edge3")
        .shading(MaterialBuilder::Shading::UNLIT)
        .blending(MaterialBuilder::BlendingMode::TRANSPARENT)
        .depthWrite(false)
        .doubleSided(true)
        .require(MaterialBuilder::VertexAttribute::CUSTOM0)
        .variable(MaterialBuilder::Variable::CUSTOM0, "across")
        .parameter("color", MaterialBuilder::UniformType::FLOAT4)     // linear, straight alpha
        .parameter("halfWidth", MaterialBuilder::UniformType::FLOAT)  // pixels
        .materialVertex(R"GLSL(
void materialVertex(inout MaterialVertexInputs material) {
    vec3 here = material.worldPosition.xyz;
    vec3 there = (getWorldFromModelMatrix() * vec4(mesh_custom0.xyz, 1.0)).xyz;
    vec4 a = getClipFromWorldMatrix() * vec4(here, 1.0);
    vec4 b = getClipFromWorldMatrix() * vec4(there, 1.0);
    // The direction on screen, of the part in front of the eye.
    float eps = 1e-3;
    vec4 pa = a.w < eps && b.w > eps ? mix(a, b, (eps - a.w) / (b.w - a.w)) : a;
    vec4 pb = b.w < eps && a.w > eps ? mix(b, a, (eps - b.w) / (a.w - b.w)) : b;
    vec2 res = getResolution().xy;
    vec2 d = (pb.xy / max(pb.w, eps) - pa.xy / max(pa.w, eps)) * res;
    float len = length(d);
    vec2 dir = len > 1e-6 ? d / len : vec2(1.0, 0.0);
    vec2 n = vec2(-dir.y, dir.x);
    float hw = materialParams.halfWidth + 0.5;  // half a pixel more on each side for anti-aliasing
    vec2 px = n * (mesh_custom0.w * hw) - dir * min(hw, 1.0);
    // World units per pixel at this depth, along the camera's right and up.
    mat4 proj = getClipFromViewMatrix();
    mat4 cam = getWorldFromViewMatrix();
    vec2 wpp = 2.0 * max(a.w, eps) / (vec2(proj[0][0], proj[1][1]) * res);
    here += cam[0].xyz * (px.x * wpp.x) + cam[1].xyz * (px.y * wpp.y);
    bool parallel = proj[3][3] > 0.5;  // a sketch's view: every line of sight runs the same way
    vec3 toEye = parallel ? cam[2].xyz : cam[3].xyz - here;
    float dist = length(toEye);
    float nearer = parallel ? 2.5 * hw * wpp.y : min(2.5 * hw * wpp.y, 0.5 * dist);
    material.worldPosition.xyz = here + toEye * (nearer / max(dist, 1e-6));
    // Both ends must agree on the sign: order them as stored.
    vec3 p = mesh_position.xyz, q = mesh_custom0.xyz;
    bool first = p.x != q.x ? p.x < q.x : p.y != q.y ? p.y < q.y : p.z < q.z;
    material.across = vec4(mesh_custom0.w * hw * (first ? 1.0 : -1.0), 0.0, 0.0, 0.0);
}
)GLSL")
        .material(R"GLSL(
void material(inout MaterialInputs material) {
    prepareMaterial(material);
    vec4 c = materialParams.color;
    float u = 1.0 - clamp(materialParams.halfWidth + 0.5 - abs(variable_across.x), 0.0, 1.0);
    float alpha = c.a * (1.0 - u * sqrt(u));  // as cad_line
    material.baseColor = vec4(c.rgb * alpha, alpha);
}
)GLSL");
    filamat::Package pkg = common(b).build(js);
    if (!pkg.isValid() || !write(out + "/cad_edge3.filamat", pkg)) {
      std::fprintf(stderr, "matgen: cad_edge3 failed\n");
      rc = 1;
    }
  }
  {  // Highlights and sketch areas in 3D: a plain translucent colour, hidden by what is in front.
    MaterialBuilder b;
    b.name("cad_tint")
        .shading(MaterialBuilder::Shading::UNLIT)
        .blending(MaterialBuilder::BlendingMode::TRANSPARENT)
        .depthWrite(false)
        .doubleSided(true)
        .parameter("color", MaterialBuilder::UniformType::FLOAT4)  // linear, straight alpha
        .material(R"GLSL(
void material(inout MaterialInputs material) {
    prepareMaterial(material);
    vec4 c = materialParams.color;
    material.baseColor = vec4(c.rgb * c.a, c.a);
}
)GLSL");
    filamat::Package pkg = common(b).build(js);
    if (!pkg.isValid() || !write(out + "/cad_tint.filamat", pkg)) {
      std::fprintf(stderr, "matgen: cad_tint failed\n");
      rc = 1;
    }
  }

  filament::Engine::destroy(&engine);
  MaterialBuilder::shutdown();
  if (rc == 0) std::printf("matgen: wrote materials to %s\n", out.c_str());
  return rc;
}
