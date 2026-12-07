<p align="center">
  <img src="tools/logo.png" alt="Logo de MistyFile" width="160">
</p>

<h1 align="center">MistyFile</h1>

<p align="center">
  Synchronisez vos sauvegardes entre votre Nintendo Switch et votre PC, en réseau local.
</p>

<p align="center">
  <a href="../../releases"><b>Télécharger</b></a> ·
  <a href="#premiers-pas">Premiers pas</a> ·
  <a href="#compiler-le-projet">Compiler</a> ·
  <a href="CHANGELOG.md">Nouveautés</a>
</p>

Vous jouez au même jeu sur PC (émulateur, portage) et sur Switch en portable ? MistyFile copie la sauvegarde la plus récente d'un appareil à l'autre, en un bouton, sans carte SD à retirer ni fichiers à déplacer à la main.

Il y a deux apps, une sur le PC et une sur la Switch. Elles ne tournent que lorsque vous les ouvrez : rien ne reste en arrière-plan.

| PC | Switch |
|---|---|
| ![Liste des jeux sur le PC](docs/images/pc.png) | ![Liste des jeux sur la Switch](docs/images/switch.png) |

> [!WARNING]
> MistyFile est en version 0.x : l'app Switch 0.5 est encore en cours d'essai sur console. Gardez une copie de vos sauvegardes importantes (par exemple avec JKSV) avant de l'utiliser.

## Fonctionnalités

- **Synchronisation dans les deux sens** : MistyFile compare les sauvegardes du PC et de la Switch et indique la plus récente pour chaque jeu. **Synchroniser** la copie dans le bon sens, ou vous choisissez vous-même avec **Envoyer** et **Recevoir**.
- **Détection des conflits** : si les deux sauvegardes ont changé, rien n'est écrasé. Vous décidez laquelle garder.
- **Jeux officiels et homebrews** : sauvegardes des jeux installés (par utilisateur) et dossiers de sauvegarde des homebrews sur la carte SD.
- **Tout se fait aussi depuis la Switch** : ajouter un jeu, choisir le dossier du PC (navigation dans les dossiers du PC), lancer les copies, changer les réglages.
- **Copies de sécurité automatiques** : avant chaque remplacement, l'ancienne sauvegarde est mise de côté, sur le PC et sur la Switch. Restauration depuis la Switch, même sans le PC.
- **Mode hors ligne sur la Switch** : sans le PC, la Switch affiche toujours la liste des jeux et leur dernier état connu.
- **Association sécurisée** : la Switch s'associe au PC une seule fois avec un code à 6 chiffres, puis se reconnecte toute seule, même après la veille.
- **Chiffrement de bout en bout** : X25519 et ChaCha20-Poly1305 sur chaque message, connexions limitées au réseau local.
- **Rapide** : SHA-256 accéléré par le processeur (PC et Switch), chiffrement vectorisé. Le Wi-Fi de la Switch reste le seul frein.
- **Icônes des jeux** : l'icône du jeu ou du `.nro`, ou une image de votre choix, identique sur le PC et la Switch.
- **Anglais et français**, réglage commun aux deux apps.

## Prérequis

- Une Nintendo Switch avec un firmware personnalisé (Atmosphère) et le menu homebrew.
- Un PC sous Windows 10 ou 11 (64 bits).
- Le PC et la Switch sur le même réseau local (Wi-Fi ou câble).

## Installation

Téléchargez la dernière version sur la page [Releases](../../releases).

**Sur le PC**
1. Décompressez `MistyFile-<version>-windows-x64.zip` dans un dossier de votre choix.
2. Lancez `MistyFile.exe`. Gardez `libwinpthread-1.dll` dans le même dossier.
3. Si Windows affiche « Windows a protégé votre ordinateur » (l'app n'est pas signée), cliquez sur **Informations complémentaires**, puis **Exécuter quand même**.
4. Au premier lancement, le pare-feu Windows demande l'accès au réseau : autorisez **les réseaux privés uniquement**. Votre Wi-Fi doit être en profil « Privé ».

**Sur la Switch**
1. Copiez `MistyFile.nro` dans le dossier `sdmc:/switch/` de la carte SD.
2. Lancez MistyFile depuis le menu homebrew.

> [!TIP]
> Si l'app se ferme au lancement depuis l'Album, lancez-la en maintenant **R** au démarrage d'un jeu : elle dispose alors de plus de mémoire.

**Mise à jour** : installez toujours la **même version des deux côtés**. Deux versions différentes refusent de se connecter (« versions incompatibles »). Les réglages, associations et copies de sécurité sont conservés.

## Premiers pas

### Associer la Switch au PC

Une seule fois, la Switch et le PC s'associent :
1. Ouvrez MistyFile sur le PC, puis sur la Switch.
2. La Switch demande l'**adresse IP du PC**. Elle est affichée dans les **Paramètres** de l'app PC, et le début est déjà rempli.
3. Le PC affiche un **code à 6 chiffres**. Saisissez-le sur la Switch.

C'est fait : le PC affiche « Switch connectée ». Le code ne sert qu'une fois et expire au bout de 5 minutes. Après 3 codes incorrects, attendez 30 secondes : le PC en affiche alors un nouveau.

Ensuite, la Switch reste associée. À chaque lancement, au réveil de la veille ou quand l'app PC est rouverte, elle se reconnecte toute seule.
- **Dissocier une Switch** : sur le PC, **Paramètres → Switch associées → Dissocier**.
- **Changer de PC** : sur la Switch, **Connexion au PC → Se connecter à un autre PC…**

### Ajouter un jeu

**Ajouter un jeu**, sur le PC ou la Switch, puis :
- **Jeu officiel** : choisissez l'utilisateur et le jeu. Le jeu doit avoir été lancé au moins une fois avec cet utilisateur.
- **Homebrew** : choisissez le dossier qui contient ses sauvegardes sur la carte SD. Vous pouvez aussi choisir son forwarder (raccourci sur l'écran d'accueil) pour reprendre son nom et son icône.

Choisissez ensuite le **dossier PC** : celui qui contient **directement** les fichiers de sauvegarde (pour un émulateur, le dossier de sauvegarde du jeu).

> [!IMPORTANT]
> Le dossier choisi est **remplacé en entier** à chaque copie. Choisissez le dossier qui contient **seulement les sauvegardes**, jamais le dossier du jeu entier (celui du `.nro`).

**Premier essai conseillé** : prenez un dossier PC vide. L'état doit être « Seulement sur la Switch ». **Synchroniser** remplit le dossier PC et l'état passe à « À jour ». Jouez un peu, quittez le jeu : l'état devient « Plus récente sur la Switch ».

## Utilisation

### États d'un jeu

| État | Signification | **Synchroniser**… |
|---|---|---|
| À jour | Même sauvegarde des deux côtés | ne fait rien |
| Plus récente sur le PC | La sauvegarde du PC a changé depuis la dernière synchronisation | copie vers la Switch |
| Plus récente sur la Switch | La sauvegarde de la Switch a changé depuis la dernière synchronisation | copie vers le PC |
| **Conflit** | Les deux sauvegardes ont changé | ne fait rien : choisissez **Envoyer** ou **Recevoir** |
| Seulement sur la Switch / sur le PC | Un seul côté a une sauvegarde | copie vers l'autre côté |
| Jeu ouvert | Le jeu tourne sur la Switch | ne fait rien : fermez-le (HOME puis X) |

La colonne **Version la plus récente** indique où se trouve la sauvegarde la plus récente : Switch, PC ou Les deux (conflit).

### Commandes sur la Switch

| Touche | Action |
|---|---|
| **A** | Entrer dans une rubrique, ouvrir un jeu, valider |
| **B** | Revenir en arrière, fermer une fenêtre |
| Croix / stick | Se déplacer, y compris sur les éléments grisés. Au bord d'une page, la page défile |
| **+** | Quitter (l'app demande confirmation si une copie est en cours) |

L'écran tactile fonctionne aussi : faites glisser une page du doigt, elle continue sur son élan quand vous la lâchez.

### Mode hors ligne (Switch)

Sans le PC (app fermée, PC éteint, pas de Wi-Fi), la Switch affiche toujours la liste des jeux avec leur dernier état connu, leurs dates et leurs icônes. On peut encore changer la langue et restaurer une copie de sécurité. Synchroniser, ajouter ou modifier un jeu demande le PC.

Ces informations sont gardées dans `sdmc:/config/MistyFile/` : un fichier `offline.txt` de quelques Ko et une icône de 64 Ko au plus par jeu. La carte SD n'est réécrite que lorsque quelque chose change.

### Langue

L'app est en anglais à la première installation. Pour passer en français : **Settings → General → Language**, sur le PC ou la Switch. La langue est commune aux deux apps : la Switch l'envoie au PC à la connexion, et inversement.

### Copies de sécurité

Avant chaque remplacement, l'ancienne sauvegarde est mise de côté :

| Où | Emplacement | Nombre gardé par jeu |
|---|---|---|
| PC | `%APPDATA%\MistyFile\backups\` | 10 (réglable, ou Désactivées) |
| Switch | `sdmc:/config/MistyFile/backups/` | 5 (réglable, ou Désactivées) |

Pour restaurer sur la Switch : **Copies de sécurité**, puis le jeu et la date. Cela fonctionne même sans le PC.

Une sauvegarde vide n'est jamais envoyée, les données reçues sont vérifiées (SHA-256) avant de remplacer quoi que ce soit, et une coupure pendant un transfert laisse l'ancienne sauvegarde en place.

## Sécurité

- **Seuls les appareils associés** peuvent se connecter. Une Switch inconnue n'obtient ni la liste des jeux, ni les dossiers du PC.
- **Tout est chiffré et authentifié** : échange de clés X25519 à chaque connexion, puis ChaCha20-Poly1305 sur chaque message. Un message modifié, rejoué ou injecté coupe la connexion.
- **Le code d'association ne se devine pas en écoutant le réseau** : l'association utilise CPace, un échange de clés protégé par mot de passe normalisé à l'IETF. Le code ne passe jamais sur le réseau.
- **Ni en essayant au hasard** : après 3 codes incorrects, l'association est bloquée 30 secondes, puis de plus en plus longtemps (jusqu'à 16 minutes). Se reconnecter ou se présenter sous un autre nom ne redonne pas d'essais.
- **Réseau local seulement** : le PC refuse les connexions qui ne viennent pas du réseau local, et la Switch ne se connecte qu'à des adresses locales.
- **Clés protégées sur le PC** par Windows (DPAPI).
- **Garde-fous** : même une Switch associée ne peut pas écrire dans Windows, Program Files, le démarrage automatique, les dossiers Microsoft d'AppData, les profils PowerShell, un disque entier ou un dossier personnel entier, y compris par un raccourci (jonction, nom court comme `PROGRA~1`). Depuis la Switch, on ne peut choisir que des dossiers des disques du PC, jamais un dossier réseau.
- **Aucun programme reçu** : le PC refuse une sauvegarde qui contient un programme, un script ou un raccourci (`.exe`, `.bat`, `.lnk`, `.ps1`, `.dll`…), et n'exécute jamais rien de ce qu'il reçoit.

MistyFile est un projet personnel : son code est public, mais il n'a pas été audité par un spécialiste de la sécurité.

À savoir : une Switch associée peut lire et écrire les dossiers de sauvegarde choisis et parcourir les dossiers du PC (hors dossiers système). N'associez que votre Switch. Sa clé est sur la carte SD (`sdmc:/config/MistyFile/pcs.txt`) : si votre carte SD est copiée, dissociez la Switch depuis le PC puis associez-la à nouveau.

## Dépannage

| Problème | Solution |
|---|---|
| « PC introuvable sur le réseau » | Saisissez l'adresse IP affichée dans les paramètres de l'app PC |
| « Le PC à l'adresse … ne répond pas » | Vérifiez que l'app PC est ouverte, le pare-feu (réseau privé), le VPN (activez le partage du réseau local), et que la box n'isole pas les appareils Wi-Fi (réseau invité) |
| Le code d'association ne s'affiche pas | Regardez la barre des tâches : MistyFile clignote. Une seule association à la fois |
| « Trop de codes incorrects » | Attendez le temps indiqué, puis reconnectez-vous : le PC affiche un nouveau code |
| La Switch ne se reconnecte plus | Elle a peut-être été dissociée : **Connexion au PC → Saisir l'adresse IP du PC…**, puis le nouveau code |
| « Versions incompatibles » | Installez la même version sur le PC et la Switch |
| « Pas encore de sauvegarde pour ce jeu et cet utilisateur » | Lancez le jeu une fois, sauvegardez, puis réessayez |
| « Dossier PC refusé » | Choisissez le dossier de sauvegarde du jeu, pas un dossier système ou personnel entier |

Le **Journal** (PC et Switch) détaille chaque opération.

## Limites connues

- L'app Switch 0.5 est encore en cours d'essai sur console.
- Une sauvegarde de jeu officiel doit déjà exister sur la Switch, et elle ne peut pas être agrandie.
- Réseau local uniquement : pas de synchronisation par Internet pour l'instant.

---

## Compiler le projet

### Organisation du code

| Dossier | Contenu |
|---|---|
| `core/` | Code commun PC et Switch : protocole, chiffrement, SHA-256, règles de sécurité, traductions (`core/lang/`) |
| `ui/`, `remote/` | Écrans communs (Dear ImGui) et logique de l'app Switch |
| `pc/` | App PC (`pc/gui/`), fausse Switch, tests automatiques |
| `switch/` | Partie propre à la console : écran, manette, accès aux sauvegardes |
| `tools/` | Logo source, génération des icônes, création des paquets de release |
| `third_party/imgui/` | [Dear ImGui](https://github.com/ocornut/imgui) |
| `docs/` | Cahier des charges et captures d'écran |

### App PC (Windows)

Il faut un compilateur C++17 MinGW-w64, CMake 3.16 ou plus et Ninja. Le plus simple : [CLion](https://www.jetbrains.com/clion/), qui les fournit. Ouvrez le dossier dans CLion et compilez la cible `MistyFile`.

En ligne de commande (Git Bash), avec les outils de CLion :
```bash
CL="$LOCALAPPDATA/Programs/CLion/bin"
export PATH="$CL/mingw/bin:$CL/cmake/win/x64/bin:$CL/ninja/win/x64:$PATH"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```
`build/MistyFile.exe` a besoin de `libwinpthread-1.dll`, copiée dans `build/` à la compilation.

### App Switch

Il faut [devkitPro](https://devkitpro.org/wiki/Getting_Started) avec le paquet `switch-dev`. Dans le terminal MSYS2 de devkitPro, depuis le dossier du projet :
```bash
cd switch
make
```
Résultat : `switch/MistyFile.nro`.

Pour l'essayer sans retirer la carte SD : appuyez sur **Y** dans le menu homebrew (netloader), puis lancez `nxlink switch/MistyFile.nro`.

### Tests

```powershell
build\mistyfile-selftest.exe C:\test\dossier-vide
build\mistyfile-uitest.exe C:\test\captures
```
- `mistyfile-selftest` : crypto (vecteurs des RFC 4231, 7748, 8439 et 9380), liaison chiffrée, attaques, association, transferts, états, copies, coupures réseau, cache hors ligne, traductions.
- `mistyfile-uitest` : les vrais écrans PC et Switch dessinés sans fenêtre et enregistrés en PNG, et la navigation à la manette.

Pour tester sans console, `mistyfile-fake-switch.exe` imite la Switch avec un dossier du PC :
```powershell
build\MistyFile.exe --local
build\mistyfile-fake-switch.exe --root C:\test\fausse-switch --ip 127.0.0.1 --loop
```
`--local` limite l'app PC à 127.0.0.1. La variable `MISTYFILE_DATA_DIR` remplace `%APPDATA%\MistyFile`, pour ne pas mélanger les tests avec votre vraie configuration.

### Ajouter une langue

1. Copiez `core/lang/fr.inc` en `core/lang/<code>.inc` (par exemple `de.inc`) et traduisez la deuxième colonne. Les `{0}`, `{1}`… sont remplacés par des valeurs et peuvent changer de place.
2. Ajoutez la langue à `kLanguages` dans `core/i18n.cpp` : code, nom, règle du pluriel, séparateur décimal.
3. Lancez `mistyfile-selftest` : il signale les textes manquants, inutilisés ou dont les `{0}` ne correspondent pas.

Dans le code, les textes sont écrits en anglais : `tr("Settings")`, `trf("Remove \"{0}\"?", name)`, `trn("{0} game", "{0} games", n)`.

### Changer le logo

Remplacez `tools/logo.png`, lancez `tools/make_icons.ps1` (il refait `switch/icon.jpg`, `pc/gui/mistyfile.ico` et `ui/logo_rgba.inc`), puis recompilez.

### Publier une version

1. Mettez le même numéro de version dans `pc/gui/app.hpp` (`kAppVersion`), `pc/gui/mistyfile.rc` (4 endroits), `switch/Makefile` (`APP_VERSION`) et `switch/source/main.cpp` (`kVersion`), et complétez [CHANGELOG.md](CHANGELOG.md). Le script vérifie que tout concorde.
2. Lancez `powershell -ExecutionPolicy Bypass -File tools\package_release.ps1`. Le script compile les deux apps à neuf, lance les tests et prépare dans `dist/` le zip Windows, le `.nro` et le fichier `SHA256SUMS.txt`.
3. Envoyez le code à jour sur GitHub : `powershell -ExecutionPolicy Bypass -File tools\prepare_upload.ps1` copie dans `dist/upload/` les fichiers du projet sans les dossiers de compilation, en lots de 100 fichiers au plus (`envoi-1`, `envoi-2`…). Sur GitHub, **Add file > Upload files**, glissez le contenu de chaque lot, puis **Commit changes**. Un fichier supprimé du projet doit aussi être supprimé sur GitHub à la main.
4. Créez la release sur GitHub avec les fichiers de `dist/<version>/`.

## Licence

MistyFile est distribué sous licence MIT : voir [LICENSE](LICENSE). Les bibliothèques incluses ont leur propre licence : voir [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

MistyFile n'est ni affilié à Nintendo, ni approuvé par Nintendo. Nintendo Switch est une marque de Nintendo.
