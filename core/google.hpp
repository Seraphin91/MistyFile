#pragma once

// Connexion à Google et accès au Google Drive (API REST v3), communs au PC et à la Switch.
//
// Connexion « appareil » (OAuth 2.0 pour appareils à saisie limitée) : l'app affiche un code,
// l'utilisateur le valide sur google.com/device depuis son téléphone ou son navigateur.
// Droit demandé : drive.file seulement (MistyFile ne voit que les fichiers qu'il a créés).
// Le jeton de renouvellement est gardé par l'appareil ; le jeton d'accès (1 heure) reste en mémoire.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "http.hpp"
#include "json.hpp"

namespace sb::google {

constexpr const char* kScope = "https://www.googleapis.com/auth/drive.file";

// Identifiant de l'app chez Google (projet Google Cloud), fixé à la compilation
// (fichier google_client.txt, jamais publié).
struct ClientId {
    std::string id;
    std::string secret;
    bool valid() const { return !id.empty() && !secret.empty(); }
};
const ClientId& builtinClient();

// ---------------------------------------------------------------- Connexion

struct DeviceCode {
    std::string deviceCode;  // secret, gardé par l'app
    std::string userCode;    // à taper sur google.com/device
    std::string url;         // page où le taper
    int interval = 5;        // secondes entre deux demandes
    int expiresIn = 1800;    // secondes
};

bool requestDeviceCode(http::Client& http, const ClientId& client, DeviceCode& out, std::string& err);

// Offline : pas de réponse (réseau), redemander au prochain tour.
enum class Poll { Pending, SlowDown, Offline, Granted, Denied, Expired, Error };
struct Tokens {
    std::string access;
    std::string refresh;
    std::chrono::steady_clock::time_point expires;
};
// Granted : tokens rempli. Denied : refus de l'utilisateur, ou droit sur le Drive décoché.
Poll pollDeviceCode(http::Client& http, const ClientId& client, const std::string& deviceCode, Tokens& out,
                    std::string& err);

// Déconnexion : Google oublie l'autorisation (au mieux : sans réseau, rien ne se passe).
void revoke(http::Client& http, const std::string& token);

// Message lisible tiré d'une réponse d'erreur de Google.
std::string errorText(const http::Response& resp);

// ---------------------------------------------------------------- Drive

struct File {
    std::string id;
    std::string name;
    std::string parent;  // premier dossier parent
    bool folder = false;
    uint64_t size = 0;
    std::string created;   // RFC 3339, UTC
    std::string modified;
    std::string description;
    std::map<std::string, std::string> props;  // appProperties (propres à MistyFile)
};

// Recherche dans le Drive : texte entre apostrophes, échappé.
std::string queryText(const std::string& text);

class Drive {
public:
    Drive(http::Client& http, ClientId client, std::string refreshToken)
        : http_(http), client_(std::move(client)), refresh_(std::move(refreshToken)) {}

    // Arrête les attentes et les transferts en cours (n'importe quel thread).
    void cancel() { cancel_ = true; }
    void resetCancel() { cancel_ = false; }
    bool cancelled() const { return cancel_; }
    // Le jeton de renouvellement a été refusé (autorisation retirée) : il faut se reconnecter.
    bool revoked() const { return revoked_; }
    // Jeton de renouvellement en cours (Google peut le remplacer : le garder s'il a changé).
    const std::string& refreshToken() const { return refresh_; }
    // Changement de compte (thread qui utilise le Drive seulement) : jetons d'une connexion, ou
    // seulement le jeton de renouvellement gardé ("" : aucun compte).
    void setTokens(const Tokens& tokens) {
        refresh_ = tokens.refresh;
        access_ = tokens.access;
        expires_ = tokens.expires;
        revoked_ = false;
    }
    void setRefreshToken(std::string refresh) {
        refresh_ = std::move(refresh);
        access_.clear();
        revoked_ = false;
    }

    // Requête authentifiée, avec nouvelles tentatives en cas de panne passagère (si retry).
    // true : réponse 2xx. Sinon err explique, et resp.status vaut 0 s'il n'y a pas eu de réponse.
    // restart : appelé avant une nouvelle tentative si sink a déjà reçu des données.
    bool call(const http::Request& req, http::Response& resp, std::string& err, bool retry = true,
              const http::Sink& sink = nullptr, const Progress& upload = nullptr,
              const std::function<bool()>& restart = nullptr);

    bool accountEmail(std::string& email, std::string& err);
    // query : syntaxe de recherche du Drive (« trashed = false » ajouté).
    bool list(const std::string& query, std::vector<File>& out, std::string& err);
    bool get(const std::string& id, File& out, std::string& err);
    bool createFolder(const std::string& name, const std::string& parent, const std::string& description,
                      const std::map<std::string, std::string>& props, File& out, std::string& err);
    // Envoi d'un fichier (nouveau si id est vide, sinon nouveau contenu du fichier id).
    // read(offset, buf, len) lit le contenu ; size octets. Petits fichiers : une requête ;
    // au-delà de 5 Mo, envoi par morceaux qui reprend après une coupure.
    using ReadAt = std::function<size_t(uint64_t offset, void* buf, size_t len)>;
    bool upload(const std::string& id, const std::string& name, const std::string& parent, const std::string& mime,
                const std::map<std::string, std::string>& props, const ReadAt& read, uint64_t size, File& out,
                std::string& err, const Progress& progress = nullptr);
    // Contenu d'un fichier. restart() est appelé avant une nouvelle tentative (tout recommencer).
    bool download(const std::string& id, const http::Sink& sink, const std::function<bool()>& restart,
                  std::string& err);
    // Nom, description et appProperties (seules les clés données changent) ; vide : inchangé.
    bool update(const std::string& id, const std::string& name, const std::string* description,
                const std::map<std::string, std::string>& props, File& out, std::string& err,
                const std::string& moveTo = "", const std::string& moveFrom = "");  // déplacement de dossier
    // Corbeille du Drive (récupérable 30 jours) ; remove : suppression définitive.
    bool trash(const std::string& id, std::string& err);
    bool remove(const std::string& id, std::string& err);

private:
    // transient : panne passagère (réseau), à réessayer.
    bool ensureAccess(bool force, bool& transient, std::string& err);
    bool sleepFor(int ms);
    bool uploadSimple(const std::string& id, const json::Value& meta, const std::string& mime, const ReadAt& read,
                      uint64_t size, File& out, std::string& err, const Progress& progress);
    bool uploadResumable(const std::string& id, const json::Value& meta, const std::string& mime,
                         const ReadAt& read, uint64_t size, File& out, std::string& err, const Progress& progress);

    http::Client& http_;
    ClientId client_;
    std::string refresh_;
    std::string access_;
    std::chrono::steady_clock::time_point expires_{};
    std::atomic<bool> cancel_{false};
    bool revoked_ = false;
};

// Fichier du Drive tiré de sa description JSON.
File fileFromJson(const json::Value& v);

}  // namespace sb::google
