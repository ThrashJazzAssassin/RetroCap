#include "clap/RetroCapPlugin.h"

#include <cstring>

namespace {

uint32_t CLAP_ABI factoryGetPluginCount(const clap_plugin_factory_t*) {
    return 1;
}

const clap_plugin_descriptor_t* CLAP_ABI factoryGetPluginDescriptor(
    const clap_plugin_factory_t*,
    uint32_t index) {
    return (index == 0) ? retrocap::RetroCapPlugin::descriptor() : nullptr;
}

const clap_plugin_t* CLAP_ABI factoryCreatePlugin(
    const clap_plugin_factory_t*,
    const clap_host_t* host,
    const char* pluginId) {
    if (!host || !pluginId) {
        return nullptr;
    }
    if (std::strcmp(pluginId, retrocap::RetroCapPlugin::descriptor()->id) != 0) {
        return nullptr;
    }
    auto* instance = new retrocap::RetroCapPlugin(host);
    return instance->clapPlugin();
}

const clap_plugin_factory_t kPluginFactory = {
    factoryGetPluginCount,
    factoryGetPluginDescriptor,
    factoryCreatePlugin
};

bool CLAP_ABI entryInit(const char*) { return true; }
void CLAP_ABI entryDeinit() {}

const void* CLAP_ABI entryGetFactory(const char* factoryId) {
    if (factoryId && std::strcmp(factoryId, CLAP_PLUGIN_FACTORY_ID) == 0) {
        return &kPluginFactory;
    }
    return nullptr;
}

} // namespace

CLAP_EXPORT extern const clap_plugin_entry_t clap_entry = {
    CLAP_VERSION_INIT,
    entryInit,
    entryDeinit,
    entryGetFactory
};
