#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include "clap/clap.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

int gFailures = 0;

void check(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++gFailures;
    }
}

struct MemoryStream {
    std::string data;
    size_t readPos = 0;
};

int64_t CLAP_ABI memWrite(const clap_ostream_t* s, const void* buf, uint64_t size) {
    auto* m = static_cast<MemoryStream*>(s->ctx);
    m->data.append(static_cast<const char*>(buf), static_cast<size_t>(size));
    return static_cast<int64_t>(size);
}

int64_t CLAP_ABI memRead(const clap_istream_t* s, void* buf, uint64_t size) {
    auto* m = static_cast<MemoryStream*>(s->ctx);
    const size_t avail = (m->readPos < m->data.size()) ? (m->data.size() - m->readPos) : 0;
    const size_t n = (size < avail) ? static_cast<size_t>(size) : avail;
    if (n > 0) {
        std::memcpy(buf, m->data.data() + m->readPos, n);
        m->readPos += n;
    }
    return static_cast<int64_t>(n);
}

struct SingleEventIn {
    clap_event_param_value_t paramEv{};
    bool hasEvent = false;
};

uint32_t CLAP_ABI inSize(const clap_input_events_t* list) {
    const auto* ctx = static_cast<const SingleEventIn*>(list->ctx);
    return ctx->hasEvent ? 1u : 0u;
}

const clap_event_header_t* CLAP_ABI inGet(const clap_input_events_t* list, uint32_t idx) {
    const auto* ctx = static_cast<const SingleEventIn*>(list->ctx);
    return (ctx->hasEvent && idx == 0) ? &ctx->paramEv.header : nullptr;
}

bool CLAP_ABI outPush(const clap_output_events_t*, const clap_event_header_t*) {
    return true;
}

const void* CLAP_ABI hostGetExt(const clap_host_t*, const char*) { return nullptr; }
void CLAP_ABI hostRequestRestart(const clap_host_t*) {}
void CLAP_ABI hostRequestProcess(const clap_host_t*) {}
void CLAP_ABI hostRequestCallback(const clap_host_t*) {}

#if defined(_WIN32)
std::wstring utf8ToWide(const char* s) {
    if (!s || !s[0]) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, out.data(), n);
    if (!out.empty() && out.back() == L'\0') out.pop_back();
    return out;
}
#endif

} // namespace

int main() {
#if defined(_WIN32)
    const std::wstring dllPath = utf8ToWide(RETROCAP_DIST_PATH);
    HMODULE mod = LoadLibraryW(dllPath.c_str());
    check(mod != nullptr, "LoadLibraryW(dist/RetroCap.clap)");
    if (!mod) {
        return 1;
    }
    const auto* entry = reinterpret_cast<const clap_plugin_entry_t*>(GetProcAddress(mod, "clap_entry"));
    check(entry != nullptr, "GetProcAddress(clap_entry)");
    if (!entry) {
        FreeLibrary(mod);
        return 1;
    }
#else
    void* mod = dlopen(RETROCAP_DIST_PATH, RTLD_NOW | RTLD_LOCAL);
    if (!mod) {
        std::fprintf(stderr, "dlopen error: %s\n", dlerror());
    }
    check(mod != nullptr, "dlopen(dist/RetroCap.clap)");
    if (!mod) {
        return 1;
    }
    const auto* entry = reinterpret_cast<const clap_plugin_entry_t*>(dlsym(mod, "clap_entry"));
    check(entry != nullptr, "dlsym(clap_entry)");
    if (!entry) {
        dlclose(mod);
        return 1;
    }
#endif

    check(entry->init(RETROCAP_DIST_PATH), "entry->init()");
    const auto* factory = static_cast<const clap_plugin_factory_t*>(entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
    check(factory != nullptr, "get_factory(CLAP_PLUGIN_FACTORY_ID)");
    check(factory && factory->get_plugin_count(factory) == 1, "plugin count == 1");

    const clap_plugin_descriptor_t* desc = factory ? factory->get_plugin_descriptor(factory, 0) : nullptr;
    check(desc != nullptr && std::strcmp(desc->id, "com.retrocap.plugin") == 0, "descriptor id");
    check(desc != nullptr && desc->description != nullptr &&
          std::strstr(desc->description, "Bitwig") == nullptr, "descriptor is DAW-agnostic");

    clap_host_t host{};
    host.clap_version = CLAP_VERSION_INIT;
    host.host_data = nullptr;
    host.name = "RetroCapSmokeHost";
    host.vendor = "RetroCap";
    host.url = "";
    host.version = "1.0.0";
    host.get_extension = hostGetExt;
    host.request_restart = hostRequestRestart;
    host.request_process = hostRequestProcess;
    host.request_callback = hostRequestCallback;

    const clap_plugin_t* plugin = factory->create_plugin(factory, &host, desc->id);
    check(plugin != nullptr, "create_plugin");
    check(plugin->init(plugin), "plugin->init");

    // Audio & note ports
    const auto* audioPorts = static_cast<const clap_plugin_audio_ports_t*>(plugin->get_extension(plugin, CLAP_EXT_AUDIO_PORTS));
    check(audioPorts && audioPorts->count(plugin, true) == 1 && audioPorts->count(plugin, false) == 1, "audio ports count");

    const auto* notePorts = static_cast<const clap_plugin_note_ports_t*>(plugin->get_extension(plugin, CLAP_EXT_NOTE_PORTS));
    check(notePorts && notePorts->count(plugin, true) == 1 && notePorts->count(plugin, false) == 1, "note ports count");

    // Tail
    const auto* tail = static_cast<const clap_plugin_tail_t*>(plugin->get_extension(plugin, CLAP_EXT_TAIL));
    check(tail && tail->get(plugin) == UINT32_MAX, "tail == UINT32_MAX");

    // Params
    const auto* params = static_cast<const clap_plugin_params_t*>(plugin->get_extension(plugin, CLAP_EXT_PARAMS));
    check(params && params->count(plugin) == 15, "params count == 15");
    if (params) {
        char buf[64]{};
        check(params->value_to_text(plugin, 1, 10.0, buf, sizeof(buf)) && std::strcmp(buf, "4 bars") == 0,
              "division value_to_text(10) == '4 bars'");
        double beatsDefault = 0.0;
        check(params->get_value(plugin, 2, &beatsDefault) && beatsDefault == 4.0,
              "beats param default == 4.0");
        check(params->value_to_text(plugin, 2, 4.0, buf, sizeof(buf)) && std::strcmp(buf, "4 bt") == 0,
              "beats value_to_text(4) == '4 bt'");
        check(params->value_to_text(plugin, 13, 1.0, buf, sizeof(buf)) && std::strcmp(buf, "Play") == 0,
              "loop play value_to_text(1) == 'Play'");
        check(params->value_to_text(plugin, 13, 0.0, buf, sizeof(buf)) && std::strcmp(buf, "Pause") == 0,
              "loop play value_to_text(0) == 'Pause'");
        double bwDefault = 1.0;
        check(params->get_value(plugin, 14, &bwDefault) && bwDefault == 0.0,
              "bitwig bridge param defaults to 0.0 (Off)");
        check(params->value_to_text(plugin, 14, 0.0, buf, sizeof(buf)) && std::strcmp(buf, "Off") == 0,
              "bitwig bridge value_to_text(0) == 'Off'");
        check(params->value_to_text(plugin, 14, 1.0, buf, sizeof(buf)) && std::strcmp(buf, "On") == 0,
              "bitwig bridge value_to_text(1) == 'On'");
    }

    // GUI
    const auto* gui = static_cast<const clap_plugin_gui_t*>(plugin->get_extension(plugin, CLAP_EXT_GUI));
#if defined(_WIN32)
    check(gui && gui->is_api_supported(plugin, CLAP_WINDOW_API_WIN32, false), "gui win32 supported");
#else
    check(gui && gui->is_api_supported(plugin, CLAP_WINDOW_API_X11, false), "gui x11 supported");
#endif

    // State round-trip (must suppress phantom PreviewActive=1)
    const auto* state = static_cast<const clap_plugin_state_t*>(plugin->get_extension(plugin, CLAP_EXT_STATE));
    check(state != nullptr, "state ext present");
    if (state && params) {
        MemoryStream ms{};
        clap_ostream_t os{ &ms, memWrite };
        check(state->save(plugin, &os), "state->save");
        check(!ms.data.empty(), "saved state non-empty");

        clap_istream_t is{ &ms, memRead };
        check(state->load(plugin, &is), "state->load");
        double prevActive = 1.0;
        params->get_value(plugin, 0, &prevActive);
        check(prevActive == 0.0, "PreviewActive suppressed to 0 after state load");
        double bwAfterLoad = 1.0;
        params->get_value(plugin, 14, &bwAfterLoad);
        check(bwAfterLoad == 0.0, "BitwigBridge remains 0 after default state load");
    }

    // Verify BitwigBridge=1 round-trips through state save/load.
    if (state && params) {
        MemoryStream msWithBw{ "{\"version\":1,\"bitwigBridge\":1}", 0 };
        clap_istream_t is{ &msWithBw, memRead };
        check(state->load(plugin, &is), "state->load(bitwigBridge=1)");
        double bwVal = 0.0;
        params->get_value(plugin, 14, &bwVal);
        check(bwVal == 1.0, "BitwigBridge == 1 after loading state with bitwigBridge=1");

        MemoryStream msSaved{};
        clap_ostream_t os{ &msSaved, memWrite };
        check(state->save(plugin, &os), "state->save(bitwigBridge=1)");
        check(msSaved.data.find("\"bitwigBridge\":1") != std::string::npos,
              "saved state contains bitwigBridge:1");

        // Restore default Off before exiting.
        MemoryStream msOff{ "{\"version\":1,\"bitwigBridge\":0}", 0 };
        clap_istream_t isOff{ &msOff, memRead };
        check(state->load(plugin, &isOff), "state->load(bitwigBridge=0)");
    }

    // Activate & run process() with a trigger param event
    check(plugin->activate(plugin, 48000.0, 64, 512), "activate(48000, 64, 512)");
    check(plugin->start_processing(plugin), "start_processing");

    std::vector<float> inL(512, 0.25f), inR(512, -0.25f), outL(512, 0.0f), outR(512, 0.0f);
    float* inPtrs[2] = { inL.data(), inR.data() };
    float* outPtrs[2] = { outL.data(), outR.data() };
    clap_audio_buffer_t inBuf{ inPtrs, nullptr, 2, 0, 0 };
    clap_audio_buffer_t outBuf{ outPtrs, nullptr, 2, 0, 0 };

    clap_event_transport_t tr{};
    tr.flags = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_HAS_BEATS_TIMELINE | CLAP_TRANSPORT_HAS_TIME_SIGNATURE | CLAP_TRANSPORT_IS_PLAYING;
    tr.tempo = 120.0;
    tr.tsig_num = 4;
    tr.tsig_denom = 4;
    tr.song_pos_beats = 0;

    SingleEventIn evCtx{};
    evCtx.hasEvent = true;
    evCtx.paramEv.header.size = sizeof(evCtx.paramEv);
    evCtx.paramEv.header.time = 0;
    evCtx.paramEv.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
    evCtx.paramEv.header.type = CLAP_EVENT_PARAM_VALUE;
    evCtx.paramEv.param_id = 0; // PreviewActive
    evCtx.paramEv.value = 1.0;

    clap_input_events_t inEv{ &evCtx, inSize, inGet };
    clap_output_events_t outEv{ nullptr, outPush };

    clap_process_t proc{};
    proc.steady_time = 0;
    proc.frames_count = 512;
    proc.transport = &tr;
    proc.audio_inputs = &inBuf;
    proc.audio_outputs = &outBuf;
    proc.audio_inputs_count = 1;
    proc.audio_outputs_count = 1;
    proc.in_events = &inEv;
    proc.out_events = &outEv;

    check(plugin->process(plugin, &proc) == CLAP_PROCESS_CONTINUE, "process() returned CLAP_PROCESS_CONTINUE");

    plugin->stop_processing(plugin);
    plugin->deactivate(plugin);
    plugin->destroy(plugin);
    entry->deinit();
#if defined(_WIN32)
    FreeLibrary(mod);
#else
    dlclose(mod);
#endif

    if (gFailures == 0) {
        std::printf("[PASS] ClapLoadSmokeTest (dist/RetroCap.clap)\n");
        return 0;
    }
    std::printf("[FAIL] ClapLoadSmokeTest: %d failure(s)\n", gFailures);
    return 1;
}
