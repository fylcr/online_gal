#ifdef ARTEMIS_ORIGINAL_LOADER
#include <private_typeinfo.h>

// The original loader asks whether to dereference a thrown object before
// returning it from __cxa_begin_catch. This entry left the modern JS ABI.
extern "C" int __cxa_is_pointer_type(const __cxxabiv1::__shim_type_info* type) {
    return dynamic_cast<const __cxxabiv1::__pointer_type_info*>(type) != nullptr;
}
#endif
