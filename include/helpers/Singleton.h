#pragma once

// BTT's singletons. On Switch 1 they are sead singletons (allocated from a sead::Heap, disposed with it).
// sead's IDisposer and heap allocation are game code, and SMO 1.4.1 (Switch 2) does not export them, so there
// the singletons are plain objects on the module's malloc heap. The heap argument of createInstance is
// ignored then.

#include "sead/heap/seadDisposer.h"

#if HK_PLATFORM_SWITCH2

# define BTT_SINGLETON(CLASS)                                                                                \
 public:                                                                                                     \
     static CLASS* instance() {                                                                              \
         return sInstance;                                                                                   \
     }                                                                                                       \
     static CLASS* createInstance(sead::Heap* heap);                                                         \
     static void deleteInstance();                                                                           \
                                                                                                             \
     CLASS(const CLASS&) = delete;                                                                           \
     CLASS& operator=(const CLASS&) = delete;                                                                \
                                                                                                             \
     static CLASS* sInstance;

# define BTT_SINGLETON_IMPL(CLASS)                                                                           \
     CLASS* CLASS::sInstance = nullptr;                                                                      \
     CLASS* CLASS::createInstance(sead::Heap*) {                                                             \
         if (!sInstance) sInstance = new CLASS();                                                            \
         return sInstance;                                                                                   \
     }                                                                                                       \
     void CLASS::deleteInstance() {                                                                          \
         delete sInstance;                                                                                   \
         sInstance = nullptr;                                                                                \
     }

#else

# define BTT_SINGLETON(CLASS) SEAD_SINGLETON_DISPOSER(CLASS)
# define BTT_SINGLETON_IMPL(CLASS) SEAD_SINGLETON_DISPOSER_IMPL(CLASS)

#endif
