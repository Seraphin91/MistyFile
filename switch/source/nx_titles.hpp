#pragma once

// Profils utilisateur, jeux installés qui ont une save, et détection d'un jeu ouvert.

#include <switch.h>

#include <string>
#include <vector>

namespace nx {

struct UserInfo {
    AccountUid uid{};
    std::string name;
};

struct GameInfo {
    u64 applicationId = 0;
    std::string idHex;       // "0100XXXXXXXXXXXX"
    std::string name;
    int64_t journalSize = 0;  // taille du journal de la save (lue dans les infos du jeu)
};

std::vector<UserInfo> listUsers();
std::vector<GameInfo> listGamesWithSave(const AccountUid& uid);

// Vrai si ce jeu tourne (même suspendu sur le menu HOME) : on ne doit pas toucher à sa save.
bool isGameRunning(u64 applicationId);

std::string toHex16(u64 value);

// Profil <-> 32 chiffres hexadécimaux (pour le PC).
std::string uidToHex(const AccountUid& uid);
bool uidFromHex(const std::string& hex, AccountUid& out);
bool u64FromHex(const std::string& hex, u64& out);

// Infos d'un jeu installé (nom, taille du journal). false s'il est introuvable.
bool lookupGame(u64 applicationId, GameInfo& out);

}  // namespace nx
