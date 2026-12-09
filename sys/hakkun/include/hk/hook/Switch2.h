#pragma once

#include "hk/Result.h"
#include "hk/types.h"
#include "hk/util/TemplateString.h"

// Switch 2 (kaiHEN / Moader) load-time hooks.
//
// Nothing can patch the game's code at runtime on Switch 2 (no MapProcessMemory, execute-only .text), so the game's
// main is patched once, at build time, by tools/s2/bake/make_hook_main.py: each hooked function's first instruction
// becomes a branch to a small stub that asks a shared dispatcher for the hook, which looks it up here, in this
// module's exported table, by the hash of the function's mangled name.
//
// main finds the table through the dynamic linker: main imports the weak symbol glslcGetVersion, which no stock
// module defines; this module exports its table under that name (exported.txt), so rtld writes the table's address
// into main's GOT entry for it at load. (nn::gfx's GlslcDll only uses the shader compiler when all eight glslc*
// imports resolve, so the game never treats this as a function.)
//
// installAtSym<"name">() registers { hash, hook, where orig() should point }. The dispatcher stores the address of
// the function's relocated first instruction (its "orig" path in main) there every time it runs a hook, so orig()
// is a plain function pointer call. Each registered name also leaves an "HKS2SYM:<name>" tag in this module's
// rodata: the build tool reads those to know which functions to patch.
namespace hk::hook::s2 {

    // FNV-1a, 32 bit, over the mangled name. make_hook_main.py computes the same.
    constexpr u32 hashName(const char* s) {
        u32 h = 0x811C9DC5;
        for (; *s; s++) {
            h ^= u8(*s);
            h *= 0x01000193;
        }
        return h;
    }

    // The layout make_hook_main.py's dispatcher reads: keep both in sync.
    struct Entry {
        u32 hash;
        u32 reserved;
        ptr hook; // where the hooked function's callers go now
        ptr* origSlot; // the dispatcher stores the function's orig path here (null: none)
    };
    static_assert(sizeof(Entry) == 24);

    constexpr size cMaxEntries = 128;

    struct Table {
        u64 count;
        Entry entries[cMaxEntries];
    };

    Result registerHook(u32 hash, ptr hook, ptr* origSlot, const char* tag);

    template <util::TemplateString Symbol>
    struct SymbolTag {
        constexpr static size cPrefix = 8;
        struct Str {
            char c[cPrefix + sizeof(Symbol.value)];
        };
        constexpr static Str make() {
            Str s {};
            const char prefix[] = "HKS2SYM:";
            for (size i = 0; i < cPrefix; i++)
                s.c[i] = prefix[i];
            for (size i = 0; i < sizeof(Symbol.value); i++)
                s.c[cPrefix + i] = Symbol.value[i];
            return s;
        }
        constexpr static Str value = make();
    };

} // namespace hk::hook::s2
