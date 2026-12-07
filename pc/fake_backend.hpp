#pragma once

// Fausse Switch sur PC, pour tester l'app PC sans console.
// Tout vit dans un dossier racine :
//   <racine>/sd/...                                  = la carte SD ("sdmc:/...")
//   <racine>/official/<title ID>/name.txt            = nom du jeu
//   <racine>/official/<title ID>/<profil>/...        = save officielle de ce profil
//   <racine>/official/<title ID>/busy                = (facultatif) simule un jeu ouvert
//   <racine>/official/<title ID>/icon.jpg            = (facultatif) image du jeu
//   <racine>/apps/<title ID>/name.txt + icon.jpg     = homebrew installé (forwarder)
//   <racine>/backups/<emplacement>/<date>/           = copies de sécurité
// Profil unique : 0123456789ABCDEF0123456789ABCDEF ("Joueur test").

#include <filesystem>
#include <string>

#include "agent.hpp"

namespace sb::pc {

class FakeBackend : public agent::Backend {
public:
    static constexpr const char* kUserId = "0123456789ABCDEF0123456789ABCDEF";

    explicit FakeBackend(std::filesystem::path root) : root_(std::move(root)) {}

    proto::Response listProfiles() override;
    proto::Response listTitles(const std::string& userId) override;
    proto::Response listDir(const std::string& sdPath) override;
    proto::Response listApps() override;
    bool readIcon(const std::string& kind, const std::string& arg, std::string& jpeg, std::string& err) override;
    std::unique_ptr<agent::ReadHandle> openRead(const agent::Location& loc, bool& missing, std::string& err) override;
    std::unique_ptr<agent::WriteHandle> openWrite(const agent::Location& loc, std::string& err) override;
    bool isBusy(const agent::Location& loc) override;

    std::filesystem::path pathOf(const agent::Location& loc) const;
    std::filesystem::path sdPath(const std::string& sdmcPath) const;
    const std::filesystem::path& root() const { return root_; }

private:
    std::filesystem::path root_;
};

}  // namespace sb::pc
