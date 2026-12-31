#ifndef NP_GAME_SWIZZLE_H
#define NP_GAME_SWIZZLE_H

#include <objc/runtime.h>

// An inherited method belongs to AppKit. Override it only on the Wine subclass.
static inline IMP np_replace(Class cls, SEL selector, IMP implementation)
{
    Method method = class_getInstanceMethod(cls, selector);
    if (!method) return NULL;
    IMP original = method_getImplementation(method);
    if (!class_addMethod(cls, selector, implementation, method_getTypeEncoding(method)))
        original = method_setImplementation(method, implementation);
    return original;
}

#endif
