#pragma once

#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace sb::gui {

std::wstring widen(const std::string& utf8);
std::string narrow(const std::wstring& wide);

// Fenêtre Windows "Choisir un dossier". Renvoie "" si annulé.
std::string pickFolder(HWND owner, const std::string& initialUtf8, const std::string& title);

// Fenêtre Windows pour le fichier de save d'un jeu DS (.sav) : un fichier existant, ou le nom d'un
// nouveau (suggestion : nom proposé, sans extension). Rien n'est écrit ici. "" si annulé.
std::string pickSaveFile(HWND owner, const std::string& initialUtf8, const std::string& suggestion,
                         const std::string& title);

// Fenêtre Windows "Ouvrir" filtrée sur les images. Renvoie "" si annulé.
std::string pickImageFile(HWND owner);

// Ouvre un dossier dans l'Explorateur. false s'il n'existe pas.
bool openInExplorer(const std::string& utf8);

// Ouvre une page web (https:// seulement) dans le navigateur par défaut.
bool openWebPage(const std::string& url);

// Met un texte dans le presse-papiers de Windows. false si une autre application le garde.
bool copyToClipboard(HWND owner, const std::string& utf8);

}  // namespace sb::gui
