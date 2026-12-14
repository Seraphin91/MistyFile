#pragma once

// Consoles gérées par MistyFile. Une app de console ne connaît que la sienne ; l'app PC montre
// une partie par console : la Switch, et la 3DS (ses propres jeux, et les jeux DS lancés dessus).
//
// Platform dit à quelle machine appartient un jeu : c'est aussi le nom de son dossier sur
// Google Drive (MistyFile/switch, MistyFile/3ds, MistyFile/nds).

#include <string>

namespace sb {

enum class Platform { Switch, Ctr, Nds };  // Ctr : jeux 3DS
enum class Console { Switch, N3ds };

constexpr Platform kPlatforms[] = {Platform::Switch, Platform::Ctr, Platform::Nds};
constexpr Console kConsoles[] = {Console::Switch, Console::N3ds};

constexpr const char* platformKey(Platform p) {
    return p == Platform::Ctr ? "3ds" : p == Platform::Nds ? "nds" : "switch";
}

inline bool platformFromKey(const std::string& key, Platform& out) {
    for (Platform p : kPlatforms) {
        if (key == platformKey(p)) {
            out = p;
            return true;
        }
    }
    return false;
}

constexpr Console consoleOf(Platform p) { return p == Platform::Switch ? Console::Switch : Console::N3ds; }

// Nom dans les fichiers de réglages, et nom affiché.
constexpr const char* consoleKey(Console c) { return c == Console::N3ds ? "3ds" : "switch"; }
constexpr const char* consoleName(Console c) { return c == Console::N3ds ? "3DS" : "Switch"; }
// Inconnu : Switch.
inline Console consoleFromKey(const std::string& key) { return key == "3ds" ? Console::N3ds : Console::Switch; }

}  // namespace sb
