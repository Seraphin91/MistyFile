// Pile des fils d'exécution : 32 Ko par défaut sur la 3DS, trop peu pour le chiffrement et les zips.
// Le lien remplace la création de fils de la bibliothèque par celle-ci (--wrap, voir le Makefile).

#include <3ds.h>

#include <cstddef>

struct __pthread_t;

extern "C" {

int __real___syscall_thread_create(struct __pthread_t** thread, void* (*func)(void*), void* arg, void* stackAddr,
                                   size_t stackSize);

int __wrap___syscall_thread_create(struct __pthread_t** thread, void* (*func)(void*), void* arg, void* stackAddr,
                                   size_t stackSize) {
    constexpr size_t kStack = 128 * 1024;
    return __real___syscall_thread_create(thread, func, arg, stackAddr, stackSize > kStack ? stackSize : kStack);
}

}  // extern "C"
