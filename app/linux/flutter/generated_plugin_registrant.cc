//
//  Generated file. Do not edit.
//

// clang-format off

#include "generated_plugin_registrant.h"

#include <omnicad_viewport/omnicad_viewport_plugin.h>

void fl_register_plugins(FlPluginRegistry* registry) {
  g_autoptr(FlPluginRegistrar) omnicad_viewport_registrar =
      fl_plugin_registry_get_registrar_for_plugin(registry, "OmnicadViewportPlugin");
  omnicad_viewport_plugin_register_with_registrar(omnicad_viewport_registrar);
}
