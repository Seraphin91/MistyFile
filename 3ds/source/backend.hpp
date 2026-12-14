#pragma once

// Accès aux saves de la vraie 3DS : jeux 3DS (installés ou en cartouche) et fichiers .sav des jeux
// DS sur la carte SD. Même règle d'or que sur la Switch : avant de remplacer une save, la version
// actuelle part dans sdmc:/3ds/MistyFile/backups/<emplacement>/<date>/ (nombre réglable, aussi par jeu).

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "agent.hpp"
#include "console_app.hpp"
#include "ctr_titles.hpp"

namespace ctr {

// Chemins sur la carte SD.
extern const std::string kAppDir;     // "/3ds/MistyFile"
extern const std::string kBackupDir;
extern const std::string kTmpDir;

class CtrBackend : public sb::agent::Backend {
public:
    explicit CtrBackend(Titles& titles) : titles_(titles) {}

    sb::Console console() const override { return sb::Console::N3ds; }
    sb::proto::Response listProfiles() override;
    sb::proto::Response listTitles(const std::string& userId) override;
    sb::proto::Response listDir(const std::string& sdPath) override;
    sb::proto::Response listApps() override;
    bool readIcon(const std::string& kind, const std::string& arg, std::string& image, std::string& err) override;
    std::unique_ptr<sb::agent::ReadHandle> openRead(const sb::agent::Location& loc, bool& missing,
                                                    std::string& err) override;
    std::unique_ptr<sb::agent::WriteHandle> openWrite(const sb::agent::Location& loc, std::string& err) override;
    bool isBusy(const sb::agent::Location& loc) override;

    // Copies de sécurité gardées par jeu (0 : aucune), et jeux qui ont leur propre nombre.
    void setBackupsToKeep(int n) { keep_ = n < 0 ? 0 : static_cast<size_t>(n); }
    void setGameBackups(const std::map<std::string, int>& byLocation) { gameKeep_ = byLocation; }
    // Avancement des copies internes (copie de sécurité, écriture dans la save).
    void setProgressHook(std::function<sb::Progress(const std::string&)> hook) { progress_ = std::move(hook); }

    std::vector<sb::compact::Host::BackupSet> listBackups();
    bool restoreBackup(const sb::compact::Host::BackupSet& set, const std::string& copy, std::string& note,
                       std::string& err);

    // Cartouche insérée : "" (aucune), "nds" (jeu DS) ou l'identifiant du jeu 3DS.
    std::string cartridge();

    // Image d'un jeu, en RGBA. false : pas d'image.
    bool gameImage(const sb::agent::Location& loc, int& side, std::vector<uint8_t>& rgba);

    // Remplace la save par le contenu de srcDir (dossier de la carte SD, déjà vérifié, d'empreinte
    // digest), après une copie de sécurité. srcDir peut être déplacé.
    bool install(const sb::agent::Location& loc, const std::string& srcDir, const sb::Sha256::Digest& digest,
                 std::string& note, std::string& err);

private:
    size_t keepFor(const sb::agent::Location& loc) const;
    sb::Progress progressFor(const std::string& label) const { return progress_ ? progress_(label) : sb::Progress(); }
    // Ce jeu est là : sa cartouche insérée, ou installé. Jamais l'un à la place de l'autre.
    bool present(const sb::agent::Location& loc, u64 id, std::string& err);
    bool openSave(const sb::agent::Location& loc, class Volume& save, bool& missing, std::string& err);
    bool installTitle(const sb::agent::Location& loc, const std::string& srcDir, const sb::Sha256::Digest& digest,
                      std::string& note, std::string& err);
    bool installFile(const sb::agent::Location& loc, const std::string& srcDir, std::string& note, std::string& err);
    bool replaceSave(const sb::agent::Location& loc, const std::string& srcDir, const sb::Sha256::Digest& digest,
                     std::string& err);
    std::string keptNote(const sb::agent::Location& loc, const std::string& backup) const;

    Titles& titles_;
    size_t keep_ = 5;
    std::map<std::string, int> gameKeep_;
    bool keepOne_ = false;  // restauration : la save actuelle est toujours gardée
    std::function<sb::Progress(const std::string&)> progress_;
};

}  // namespace ctr
