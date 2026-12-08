#pragma once

// Page « Compte Google » du mode Google Drive, la même sur le PC et sur la Switch : connexion
// par code (à taper sur la page de Google, avec un téléphone ou un ordinateur), compte connecté,
// déconnexion.

#include <functional>
#include <string>

#include "screens.hpp"
#include "ui_model.hpp"

namespace sb::ui {

// openUrl : ouvre la page de Google dans le navigateur (bouton, et lien cliquable) ; copyText : met
// un texte dans le presse-papiers (boutons « Copier » du lien et du code). Vides (Switch) : ni lien
// cliquable, ni boutons.
void drawGooglePage(CloudAccount& cloud, Screens& screens,
                    const std::function<bool(const std::string& url)>& openUrl,
                    const std::function<bool(const std::string& text)>& copyText);

// Section « Compte Google » de la page Paramètres : l'adresse du compte (ou « Non connecté ») ;
// la choisir ouvre la page du compte.
void drawGoogleSettingsRows(const CloudAccount& cloud, Screens& screens);

}  // namespace sb::ui
