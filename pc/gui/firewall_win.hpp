#pragma once

// Pare-feu Windows (Windows Defender) et mode réseau local : la Switch se connecte au PC
// (ports 47820 à 47822), sur le réseau local seulement. Rien n'est à ouvrir sur la box : seul
// le pare-feu de ce PC peut bloquer. Le mode Google Drive n'écoute aucun port.

#include <windows.h>

#include <string>

namespace sb::gui::firewall {

enum class State {
    Unknown,        // pas pu le savoir (autre pare-feu, service arrêté...) : rien n'est affiché
    Allowed,        // les connexions de la Switch arrivent à MistyFile
    Blocked,        // bloquées sur le réseau privé (ou de domaine) : « Autoriser » règle ça
    PublicNetwork,  // réseau en profil « Public » : MistyFile n'y est pas autorisé, et ne le sera pas
};

// Argument de l'instance lancée en administrateur par requestAllow (elle s'arrête aussitôt).
constexpr const char* kAllowArg = "--allow-local-network";

// Lit la configuration du pare-feu, sans rien changer. Lent (lit toutes les règles) : à
// appeler hors du thread de l'interface.
State check();
State checkProgram(const std::wstring& exe);  // même chose pour un autre programme (tests)

// Relance MistyFile en administrateur (fenêtre de Windows) avec kAllowArg, et attend la fin.
// Hors du thread de l'interface. false : refusé ou échec (err, traduit).
bool requestAllow(HWND owner, std::string& err);

// Dans l'instance en administrateur : autorise ce programme en entrée sur les réseaux privés et
// de domaine, depuis le sous-réseau local seulement (jamais Internet, jamais les réseaux
// publics). Les blocages de ce programme sur ces réseaux sont levés. Code de sortie (0 : fait).
int applyAllow();

}  // namespace sb::gui::firewall
