#pragma once

// Ce qu'une console (ou un test) fournit à l'app : ses saves, ses petits fichiers, son réseau et ses
// claviers. Sans interface : l'app Switch (écrans Dear ImGui) et l'app 3DS (ses propres écrans) en
// partent toutes les deux, comme le mode Google Drive (drive_model).

#include <map>
#include <string>
#include <vector>

#include "agent.hpp"

namespace sb::remote {

class ConsoleHost {
public:
    virtual ~ConsoleHost() = default;
    virtual agent::Backend& backend() = 0;
    virtual std::string deviceName() = 0;
    // Petits fichiers de l'app (dernière IP, identité de la console, PC associés).
    virtual std::string loadText(const std::string& name) = 0;
    virtual bool saveText(const std::string& name, const std::string& text) = 0;
    virtual bool removeFile(const std::string& name) {
        (void)name;
        return false;
    }
    // Adresses où chercher le PC (diffusion générale et diffusion du réseau local).
    virtual std::vector<std::string> broadcastTargets() = 0;
    // Clavier numérique pour l'adresse IP ; false si annulé.
    virtual bool askIp(const std::string& initial, std::string& out) = 0;
    // Clavier numérique pour le code d'association affiché sur le PC ; false si annulé.
    virtual bool askCode(const std::string& header, const std::string& guide, std::string& out) = 0;
    // Dessine une image complète (pendant les transferts, qui bloquent la boucle principale).
    virtual void renderFrame() = 0;
    virtual void setKeepAwake(bool on) { (void)on; }
    // Copies de sécurité gardées par jeu sur la console (0 : aucune).
    virtual void setBackupsToKeep(int n) { (void)n; }
    // Jeux qui ont leur propre nombre de copies : emplacement (Location::key()) -> nombre.
    virtual void setGameBackups(const std::map<std::string, int>& byLocation) { (void)byLocation; }
    // Dossier des fichiers de passage du mode Google Drive (zips), qui existe et ne contient
    // que les nôtres ; "" : indisponible.
    virtual std::string tempDir() { return ""; }
    // Secret propre à la console (jamais écrit sur la carte SD), pour chiffrer le compte Google ;
    // false : indisponible (le compte n'est alors pas gardé).
    virtual bool deviceSecret(std::string& out) {
        (void)out;
        return false;
    }
};

}  // namespace sb::remote
