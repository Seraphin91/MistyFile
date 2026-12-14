#pragma once

// Opérations de synchronisation d'un jeu, exécutées sur le thread réseau.
//
// Statut d'un jeu, à 3 empreintes :
//   S = save de la Switch, P = save du PC, R = référence (dernière synchro).
//   S == P            -> à jour
//   S == R, P change  -> le PC est plus récent      -> envoyer vers la Switch
//   P == R, S change  -> la Switch est plus récente -> récupérer sur le PC
//   les deux changent -> conflit : l'utilisateur choisit

#include <filesystem>
#include <memory>
#include <mutex>
#include <string>

#include "agent.hpp"
#include "config.hpp"
#include "engine.hpp"
#include "model.hpp"

namespace sb::pc {

struct LocalInfo {
    bool exists = false;  // faux si le dossier est absent ou vide
    std::string hashHex;
    uint64_t files = 0;
    uint64_t bytes = 0;
};

struct GameState {
    bool pcKnown = false;
    LocalInfo pc;
    std::string pcError;

    bool swKnown = false;
    agent::SaveInfo sw;
    std::string swError;
    bool swBusy = false;  // jeu ouvert sur la Switch

    int pending = 0;          // travaux en attente ou en cours pour ce jeu
    std::string lastMessage;  // résultat de la dernière opération
    bool lastOk = true;
};

using Verdict = model::Verdict;

Verdict verdictOf(const GameConfig& game, const GameState& state);

// Ce que fait un bouton : Smart = "Mettre à jour", Push = "Envoyer", Pull = "Récupérer".
using SyncMode = model::SyncMode;
enum class SyncAction { Nothing, Push, Pull };

// Choisit le sens de la copie. Si rien n'est à copier, message explique pourquoi
// et ok dit si c'est normal (déjà à jour) ou un problème (conflit, rien à envoyer...).
SyncAction decideSync(SyncMode mode, Verdict verdict, bool pcExists, bool switchExists, bool& ok,
                      std::string& message);

// Dossier PC accepté pour une save (pas la racine d'un disque, etc.).
bool checkPcDir(const std::string& utf8, std::filesystem::path& out, std::string& err);

// Où est la save d'un jeu sur ce PC : un dossier, ou un seul fichier (jeu DS). Pour un fichier, rien
// d'autre n'est jamais touché autour : toutes les saves DS sont souvent dans le même dossier.
struct PcPlace {
    std::filesystem::path path;
    bool file = false;

    bool empty() const;  // pas (encore) de save ici
    std::unique_ptr<TreeReader> reader() const;
    // Dossier, juste à côté, où une save reçue est préparée (même disque : remplacement d'un coup).
    std::filesystem::path incoming(const char* suffix) const;
};
// Emplacement accepté pour ce jeu : dossier (checkPcDir) ou fichier .sav hors des dossiers du système.
bool checkPcPlace(const std::string& utf8, const agent::Location& loc, PcPlace& out, std::string& err);

bool describePc(const std::string& pcDir, const agent::Location& loc, LocalInfo& out, std::string& err);

// refused = la Switch a refusé (ex. jeu ouvert) : ce n'est pas une panne.
bool describeSwitch(JobContext& ctx, const agent::Location& loc, agent::SaveInfo& out, bool& busy,
                    std::string& err);

// Switch -> PC. backupDir : dossier des copies de ce jeu sur le PC.
bool pullToPc(JobContext& ctx, const GameConfig& game, const std::filesystem::path& backupDir, int keep,
              std::string& hashOut, std::string& note, std::string& err);

// PC -> Switch.
bool pushToSwitch(JobContext& ctx, const GameConfig& game, std::string& hashOut, std::string& note,
                  std::string& err);

// Garde les `keep` copies les plus récentes dans dir.
void pruneBackups(const std::filesystem::path& dir, int keep);

// Un seul accès à la fois aux dossiers des saves du PC : le mode local (Switch) et le mode
// Google Drive travaillent chacun sur leur thread, jamais sur un dossier au même moment.
// Pris par describePc, pushToSwitch et installIncoming (ne pas le prendre autour d'eux).
std::mutex& pcSaveMutex();

// Remplace la save du PC par celle préparée dans le dossier incoming, d'empreinte digest : relecture
// du disque, copie de sécurité de l'ancienne save (keep copies au plus), puis échange d'un coup.
// incoming est supprimé dans tous les cas. note : ce qu'est devenue l'ancienne save.
bool installIncoming(const PcPlace& place, const std::filesystem::path& incoming,
                     const Sha256::Digest& digest, const std::filesystem::path& backupDir, int keep, std::string& note,
                     std::string& err);

}  // namespace sb::pc
