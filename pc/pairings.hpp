#pragma once

// Switch associées à ce PC, et identité du PC (fichier pairings.ini du dossier de données).
// Sous Windows, les clés d'association sont chiffrées par le système (DPAPI) : le fichier
// copié sur un autre ordinateur ou une autre session ne sert à rien.
// Utilisable depuis n'importe quel thread.

#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#include "crypto.hpp"

namespace sb::pc {

struct PairedSwitch {
    std::string id;
    std::string name;
    std::string added;     // date d'association
    std::string lastSeen;  // dernière connexion
};

class PairingStore {
public:
    // Lit le fichier (le crée avec une nouvelle identité s'il n'existe pas).
    bool load(const std::filesystem::path& file, std::string& err);

    std::string pcId() const;
    bool find(const std::string& id, crypto::Key& key) const;
    void add(const std::string& id, const std::string& name, const crypto::Key& key);
    bool remove(const std::string& id);
    void seen(const std::string& id, const std::string& name);
    std::vector<PairedSwitch> list() const;

private:
    struct Item {
        PairedSwitch info;
        crypto::Key key{};
    };
    bool saveLocked(std::string& err) const;

    mutable std::mutex mutex_;
    std::filesystem::path file_;
    std::string pcId_;
    std::vector<Item> items_;
};

// Chiffre / déchiffre un secret pour la session Windows de l'utilisateur (DPAPI).
// Ailleurs que sous Windows : copie telle quelle.
bool protectSecret(const std::string& plain, std::string& out);
bool unprotectSecret(const std::string& sealed, std::string& out);

}  // namespace sb::pc
