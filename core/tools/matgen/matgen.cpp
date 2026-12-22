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

  filament::Engine::destroy(&engine);
  MaterialBuilder::shutdown();
  if (rc == 0) std::printf("matgen: wrote materials to %s\n", out.c_str());
  return rc;
}
