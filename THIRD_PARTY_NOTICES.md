# Composants tiers

MistyFile utilise les composants suivants. Chacun reste sous sa propre licence.

| Composant | Utilisé par | Licence | Texte de la licence |
|---|---|---|---|
| [Dear ImGui](https://github.com/ocornut/imgui) | PC et Switch | MIT | [third_party/imgui/LICENSE.txt](third_party/imgui/LICENSE.txt) |
| stb_truetype, stb_rect_pack, stb_textedit (fournis avec Dear ImGui) | PC et Switch | MIT ou domaine public, au choix | en fin de chaque fichier `third_party/imgui/imstb_*.h` |
| [miniz](https://github.com/richgel999/miniz) 3.1.2 (fichiers zip des sauvegardes sur Google Drive) | PC, Switch et 3DS | MIT | [third_party/miniz/LICENSE](third_party/miniz/LICENSE) |
| [libnx](https://github.com/switchbrew/libnx) | Switch | ISC | [LICENSE.md de libnx](https://github.com/switchbrew/libnx/blob/master/LICENSE.md) |
| [libctru](https://github.com/devkitPro/libctru), [citro3d](https://github.com/devkitPro/citro3d) et [citro2d](https://github.com/devkitPro/citro2d) | 3DS | zlib | fichiers README.md ou LICENSE de chaque projet |
| [Mbed TLS](https://github.com/Mbed-TLS/mbedtls) (connexions à Google) | 3DS | Apache 2.0 | [LICENSE de Mbed TLS](https://github.com/Mbed-TLS/mbedtls/blob/development/LICENSE) |
| winpthreads de [MinGW-w64](https://www.mingw-w64.org/) (`libwinpthread-1.dll`) | PC | MIT et BSD | `licenses/winpthreads.txt` dans le zip Windows |
| Bibliothèques d'exécution de GCC (libstdc++, libgcc) | PC, Switch et 3DS | GPL v3 avec l'exception GCC Runtime Library | aucune obligation pour le programme compilé |

Les polices viennent du système (Segoe UI sur Windows, police système sur la Switch et la 3DS) : elles ne sont pas distribuées avec MistyFile.
