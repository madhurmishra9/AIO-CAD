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
  {  // B-rep edges as 1-px lines (wide/dashed lines arrive with the CAD overlay, ADR-007).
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
    // Patterns smaller than a few pixels read as continuous lines.
    if (count > 0.0 && total > 4.0 * wpp) {
        float a = mod(variable_dash.x, total);
        float acc = 0.0;
        bool on = true;
        for (int i = 0; i < 6; ++i) {
            if (float(i) >= count) break;
            float e = i < 4 ? materialParams.dashA[i] : materialParams.dashB[i - 4];
            float l = e == 0.0 ? wpp : abs(e);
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

  filament::Engine::destroy(&engine);
  MaterialBuilder::shutdown();
  if (rc == 0) std::printf("matgen: wrote materials to %s\n", out.c_str());
  return rc;
}
