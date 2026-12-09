#include "hk/hook/Switch2.h"
#include "hk/hook/results.h"

#if HK_PLATFORM_SWITCH2

// The hook table, exported under the name main imports weakly (see Switch2.h). exported.txt must list it.
extern "C" __attribute__((visibility("default"), used)) hk::hook::s2::Table glslcGetVersion;
hk::hook::s2::Table glslcGetVersion {};

namespace hk::hook::s2 {

    // Each entry's "HKS2SYM:<name>" tag, kept referenced so the linker keeps it for the build tool to find.
    __attribute__((used)) static const char* sTags[cMaxEntries] {};

    Result registerHook(u32 hash, ptr hook, ptr* origSlot, const char* tag) {
        Table& table = glslcGetVersion;
        for (u64 i = 0; i < table.count; i++) {
            if (table.entries[i].hash == hash) // that function is hooked already
                return ResultAlreadyInstalled();
        }
        HK_UNLESS(table.count < cMaxEntries, ResultOutOfBounds());
        Entry& e = table.entries[table.count];
        e.hash = hash;
        e.reserved = 0;
        e.hook = hook;
        e.origSlot = origSlot;
        sTags[table.count] = tag;
        __atomic_store_n(&table.count, table.count + 1, __ATOMIC_RELEASE); // the dispatcher sees whole entries only
        return ResultSuccess();
    }

} // namespace hk::hook::s2

#endif
