// Défauts du réseau d'une vraie 3DS, reproduits dans l'émulateur (édition des liens avec --wrap).
// SO_ERROR : juste après une connexion, la console répond encore « connexion en cours », sous la
// forme du numéro d'erreur de son propre service (-26) et non de la bibliothèque.

#include <sys/socket.h>

extern "C" {

int __real_getsockopt(int fd, int level, int option, void* value, socklen_t* size);

int __wrap_getsockopt(int fd, int level, int option, void* value, socklen_t* size) {
    const int rc = __real_getsockopt(fd, level, option, value, size);
    if (rc == 0 && level == SOL_SOCKET && option == SO_ERROR && *static_cast<int*>(value) == 0) *static_cast<int*>(value) = -26;
    return rc;
}

}  // extern "C"
