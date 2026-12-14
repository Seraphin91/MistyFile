#pragma once

// Tests du mode Google Drive (mistyfile-selftest), sans Internet : un faux Google en mémoire
// répond comme le vrai (connexion par code, Drive, envoi par morceaux, coupures, pannes).

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace sb::selftest {

using Check = std::function<void(bool ok, const std::string& what)>;

// work : dossier de travail vide ; ctlPortBase : premier d'une vingtaine de ports libres.
void testCloud(const std::filesystem::path& work, uint16_t ctlPortBase, const Check& check);

}  // namespace sb::selftest
