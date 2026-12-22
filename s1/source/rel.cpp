// SPDX-License-Identifier: GPL-2.0-or-later
// Syriinge plugin entry. Same ABI as P+ v3.2's plugins (sy_core 0.6.0): _prolog(CoreApi*) installs
// the hooks and returns the plugin's meta. Our own PluginMeta layout, as Brawl Online's loader does,
// so no Version constructor (sscanf) runs.

typedef unsigned int u32;
class CoreApi;
void s1Install(CoreApi* api);

namespace {
struct PluginMeta {
    char name[20];
    char author[20];
    int version[3];
    int syVersion[3];
    void (*main)(CoreApi*);
};
#ifndef PPS1_PATCH
#define PPS1_PATCH 0
#endif
const PluginMeta META = {"PPS1", "pplus-wii-online", {0, 3, PPS1_PATCH}, {0, 6, 0}, 0};
}  // namespace

extern "C" {
const PluginMeta* _prolog(CoreApi* api)
{
    s1Install(api);
    return &META;
}
void _epilog() {}
void _unresolved() {}
}
