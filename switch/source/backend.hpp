#pragma once

// Accès aux saves de la vraie Switch pour l'agent : saves officielles (NAND)
// et dossiers de la carte SD (jeux homebrew).
//
// Règle d'or : avant de remplacer une save, la version actuelle part dans
// sdmc:/config/MistyFile/backups/<emplacement>/<date>/ (nombre réglable, aussi par jeu).

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "agent.hpp"
#include "nx_titles.hpp"

namespace nx {

extern const std::string kAppDir;
extern const std::string kBackupDir;
extern const std::string kTmpDir;
// Copies de sécurité gardées par jeu sur la Switch (0 : aucune ; réglage de la Switch).
void setBackupsToKeep(size_t n);
size_t backupsToKeep();
// Jeux qui ont leur propre nombre de copies (choisi dans la page du jeu) : Location::key() -> nombre.
void setGameBackups(std::map<std::string, size_t> byLocation);

std::string timestamp();

// Barre d'avancement des copies internes (copie de sécurité, écriture dans la save).
void setProgressHook(std::function<sb::Progress(const std::string&)> hook);

class SwitchBackend : public sb::agent::Backend {
public:
    explicit SwitchBackend(std::vector<UserInfo> users) : users_(std::move(users)) {}

    sb::proto::Response listProfiles() override;
    sb::proto::Response listTitles(const std::string& userId) override;
    sb::proto::Response listDir(const std::string& sdPath) override;
    sb::proto::Response listApps() override;
    bool readIcon(const std::string& kind, const std::string& arg, std::string& jpeg, std::string& err) override;
    std::unique_ptr<sb::agent::ReadHandle> openRead(const sb::agent::Location& loc, bool& missing,
                                                    std::string& err) override;
    std::unique_ptr<sb::agent::WriteHandle> openWrite(const sb::agent::Location& loc, std::string& err) override;
    bool isBusy(const sb::agent::Location& loc) override;

private:
    std::vector<UserInfo> users_;
};

// Installe le contenu de srcDir (dossier de la SD, d'empreinte attendue expected)
// à l'emplacement loc, après une copie de sécurité. srcDir peut être déplacé.
bool installTree(const sb::agent::Location& loc, const std::string& srcDir, const sb::Sha256::Digest& expected,
                 std::string& backupNote, std::string& err);

// Copies de sécurité, pour le menu de restauration de la Switch.
struct BackupSet {
    std::string dir;     // sdmc:/config/MistyFile/backups/<clé>
    std::string label;   // nom du jeu ou chemin
    sb::agent::Location loc;
    std::vector<std::string> copies;  // dates, la plus récente d'abord
};
std::vector<BackupSet> listBackups(const std::vector<UserInfo>& users);
bool restoreBackup(const BackupSet& set, const std::string& copy, std::string& backupNote, std::string& err);

}  // namespace nx
