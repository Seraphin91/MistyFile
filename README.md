<p align="center">
  <img src="tools/logo.png" alt="Logo de MistyFile" width="160">
</p>

<h1 align="center">MistyFile</h1>

<p align="center">
  Synchronisez vos sauvegardes entre votre Nintendo Switch ou 3DS et votre PC, en réseau local.<br>
  Ou gardez-les sur votre Google Drive.
</p>

<p align="center">
  <a href="../../releases"><b>Télécharger</b></a> ·
  <a href="#premiers-pas">Premiers pas</a> ·
  <a href="#compiler-le-projet">Compiler</a> ·
  <a href="CHANGELOG.md">Nouveautés</a>
</p>

Vous jouez au même jeu sur PC (émulateur, portage) et sur Switch en portable ? MistyFile copie la sauvegarde la plus récente d'un appareil à l'autre, en un bouton, sans carte SD à retirer ni fichiers à déplacer à la main.

Il y a une app sur le PC et une sur la console. Elles ne tournent que lorsque vous les ouvrez : rien ne reste en arrière-plan.

Nouveau : la [3DS et les jeux DS](#3ds-et-ds-version-dessai), en version d'essai.

| PC | Switch |
|---|---|
| ![Liste des jeux sur le PC](docs/images/pc.png) | ![Liste des jeux sur la Switch](docs/images/switch.png) |

> [!TIP]
> MistyFile met l'ancienne sauvegarde de côté avant chaque remplacement. Avant votre premier essai, gardez quand même une copie de vos sauvegardes importantes (par exemple avec JKSV).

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
- **Google Drive (PC et Switch)** : synchronisez vos sauvegardes avec votre Google Drive, avec leurs anciennes versions, depuis le PC comme depuis la Switch, sans être sur le même réseau. Rien à configurer : connexion par code, sans mot de passe dans MistyFile. MistyFile ne voit que les fichiers qu'il a créés.
- **Icônes des jeux** : l'icône du jeu ou du `.nro`, ou une image de votre choix, identique sur le PC et la Switch, aussi en mode Google Drive.
- **Anglais et français**, réglage commun aux deux apps.
- **Petits sons sur la Switch** : clics doux pour le curseur, A, B et le bord des listes, deux notes pour une copie terminée ou ratée. Originaux, calculés par l'app (aucun fichier son), au volume de la console ; à couper dans **Paramètres → Sons de l'interface**.

## Prérequis

- Une Nintendo Switch avec un firmware personnalisé (Atmosphère) et le menu homebrew.
- Un PC sous Windows 10 ou 11 (64 bits).
- Mode Réseau local : le PC et la Switch sur le même réseau local (Wi-Fi ou câble). Rien à ouvrir sur la box (voir [Réseau et ports](#réseau-et-ports)).
- Mode Google Drive : un compte Google et un accès à Internet, sur n'importe quel réseau.

## Installation

Téléchargez la dernière version sur la page [Releases](../../releases).

**Sur le PC**
1. Décompressez `MistyFile-<version>-windows-x64.zip` dans un dossier de votre choix.
2. Lancez `MistyFile.exe`. Gardez `libwinpthread-1.dll` dans le même dossier.
3. Si Windows affiche « Windows a protégé votre ordinateur » (l'app n'est pas signée), cliquez sur **Informations complémentaires**, puis **Exécuter quand même**.
4. Au premier lancement, le pare-feu Windows demande l'accès au réseau : autorisez **les réseaux privés uniquement**. Votre Wi-Fi doit être en profil « Privé ». Si la Switch ne trouve pas le PC, l'app PC vous dit pourquoi et propose de corriger (voir [Réseau et ports](#réseau-et-ports)).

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

De petits sons accompagnent la navigation : un petit clic quand le curseur bouge, un clic feutré pour **A** et plus sourd pour **B**, un petit coup sur du bois quand rien ne bouge (bord de liste, élément grisé), deux notes claires quand une copie est terminée et deux coups sourds si elle a échoué. Ils suivent le volume de la console. Pour les couper : **Paramètres → Cette Switch → Sons de l'interface**.

### Mode hors ligne (Switch)

Sans le PC (app fermée, PC éteint, pas de Wi-Fi), la Switch affiche toujours la liste des jeux avec leur dernier état connu, leurs dates et leurs icônes. On peut encore changer la langue et restaurer une copie de sécurité. Synchroniser, ajouter ou modifier un jeu demande le PC.

Ces informations sont gardées dans `sdmc:/config/MistyFile/` : un fichier `offline.txt` de quelques Ko et une icône de 64 Ko au plus par jeu. La carte SD n'est réécrite que lorsque quelque chose change.

### Mode Google Drive (PC et Switch)

Le mode **Google Drive** de l'écran d'accueil range vos sauvegardes dans un dossier « MistyFile » de votre Google Drive. Le PC et la Switch s'y synchronisent chacun de leur côté, sans être sur le même réseau ni allumés en même temps : par exemple, envoyez la sauvegarde depuis la Switch, puis recevez-la sur le PC plus tard.

1. **Compte Google → Se connecter à Google.** MistyFile affiche un code. Sur un téléphone ou un ordinateur, ouvrez `google.com/device` (ou scannez le QR code affiché avec un téléphone), saisissez le code et autorisez MistyFile. Sur le PC, cliquez sur l'adresse pour ouvrir la page, ou utilisez les boutons **Copier**. Votre mot de passe n'entre jamais dans MistyFile. Rien d'autre à configurer.
2. **Ajouter un jeu** sur la Switch (son emplacement de sauvegarde, et si vous voulez son forwarder pour l'image), puis synchronisez-le : sa sauvegarde et son image partent sur le Drive. Sur le PC, la page « Comment ajouter un jeu ? » le rappelle.
3. **Synchroniser**, **Envoyer** et **Recevoir** marchent comme en réseau local, entre cet appareil et le Drive, avec les mêmes états et la même détection des conflits.
4. Un jeu envoyé par un autre appareil apparaît « Seulement sur Google Drive » (sur le PC, après **Tout actualiser**) : ouvrez-le, ajoutez-le (sur le PC, choisissez son dossier PC), puis synchronisez.

**Deux listes séparées** : le mode Réseau local et le mode Google Drive ont chacun leur liste de jeux et leurs réglages de synchronisation. Ajouter, modifier ou retirer un jeu dans un mode ne change jamais l'autre. Retirer un jeu d'une liste ne supprime aucune sauvegarde ; en mode Google Drive, MistyFile propose aussi **Effacer aussi de Google Drive** (pour tous vos appareils).

Sur le Drive, chaque jeu a son dossier : la sauvegarde actuelle et ses anciennes versions, et son image (`icon.png`). « Supprimer de Google Drive » met le jeu dans la corbeille du Drive (récupérable pendant 30 jours).

**Copies de sécurité en mode Google Drive** : deux réglages séparés, dans les Paramètres et dans la page de chaque jeu.

| Réglage | Où sont les copies | Partagé ? |
|---|---|---|
| « Copies sur cette Switch (carte SD) » / « Copies sur ce PC » | sur l'appareil, avant chaque réception | non : propre à chaque appareil |
| « Copies sur Google Drive » | anciennes versions sur le Drive, avant chaque envoi | **oui** : enregistré sur le Drive, le même sur la Switch et sur tous vos PC (10 par défaut) |

Changer « Copies sur Google Drive » sur un appareil le change partout (visible sur les autres après **Actualiser**). Un nouveau nombre s'applique au prochain envoi.

**Images des jeux** : la Switch fait l'image de chaque jeu dès son ajout, comme en mode Réseau local (icône du jeu, d'un forwarder du même nom ou d'un `.nro` rangé avec la save), ou celle que vous choisissez (ligne « Icône » de la page du jeu). Elle part sur le Drive avec la sauvegarde, puis s'affiche sur vos PC après leur actualisation. Chaque appareil garde sa copie (la Switch sur la carte SD, 64 Ko au plus par jeu ; le PC dans `drive_icons`) : les images restent affichées hors ligne, même si le Drive ne les a plus. Une image choisie sur le PC (mode Réseau local, même emplacement) remplace aussi celle du Drive.

Les versions publiées contiennent déjà tout ce qu'il faut. Pour compiler MistyFile vous-même avec le mode Google Drive, suivez [docs/GOOGLE_CLOUD.md](docs/GOOGLE_CLOUD.md).

### 3DS et DS (version d'essai)

> [!WARNING]
> L'app 3DS est nouvelle. Gardez une copie de vos sauvegardes importantes (par exemple avec Checkpoint) avant le premier essai.

Pour tous les modèles de 3DS et de 2DS, avec un firmware personnalisé (Luma3DS).
1. Téléchargez l'app sur la page [Releases](../../releases), puis installez-la de l'une des deux façons :
   - **sur le menu HOME** (conseillé) : copiez `MistyFile.cia` sur la carte SD, puis installez-le avec FBI (**SD**, le fichier, **Install CIA**) ou GodMode9. MistyFile apparaît sur le menu HOME, avec sa bannière ; le fichier `.cia` peut ensuite être effacé ;
   - sans rien installer : copiez `MistyFile.3dsx` dans `sdmc:/3ds/MistyFile/`, puis lancez-le depuis le Homebrew Launcher.

   Les deux utilisent les mêmes réglages, les mêmes jeux et la même association avec le PC (`sdmc:/3ds/MistyFile/`).
2. Choisissez **Google Drive** ou **Réseau local**, comme sur la Switch.
3. Sur le PC (version 1.1.0 ou plus récente), choisissez la même chose, puis **3DS / DS**. En réseau local, l'association se fait comme avec la Switch : adresse IP du PC, puis code à 6 chiffres.
4. Onglet **Ajouter** : la cartouche insérée est en haut (ou « Vide »), puis les jeux 3DS installés, puis les jeux DS.

| | Sur la 3DS | Sur le PC |
|---|---|---|
| Jeu 3DS, en cartouche ou dématérialisé | sa sauvegarde, créée en lançant le jeu une première fois | le dossier qui contient ses fichiers (émulateur : `…/title/<haut>/<bas>/data/00000001`) |
| Jeu DS (TWiLight Menu++, nds-bootstrap) | son fichier `.sav` sur la carte SD | un fichier `.sav` |

Boutons : **A** valider, **B** retour, **L** et **R** changer d'onglet, **X** tout synchroniser, **Y** tout vérifier, **START** quitter (retour au menu HOME). Tout se fait aussi au stylet.

Sur Google Drive, les jeux sont rangés dans les dossiers `3ds` et `nds`. Les copies de sécurité de la console sont dans `sdmc:/3ds/MistyFile/backups/`.

Pas encore possible : données supplémentaires de certains jeux (« extdata »), sauvegardes des cartouches DS, DSiWare et console virtuelle.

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
- **Google Drive** : connexion par code, sans mot de passe dans MistyFile. L'accès est limité aux fichiers créés par MistyFile (`drive.file`). L'autorisation est gardée chiffrée : par Windows (DPAPI) sur le PC, avec une clé liée à la console sur la Switch (copiée sur une autre console, elle ne sert à rien). Si vous perdez votre carte SD, retirez l'accès de MistyFile dans votre compte Google (Sécurité → Applications tierces). Les échanges passent en HTTPS, avec les certificats vérifiés (par Windows sur le PC, par le service SSL de la console sur la Switch). Une sauvegarde reçue du Drive passe par les mêmes contrôles qu'en réseau local : SHA-256 vérifié, noms de fichiers dangereux et programmes refusés, taille limitée.
- **Sur le Drive, les sauvegardes sont des fichiers zip ordinaires** : elles sont protégées par votre compte Google, mais MistyFile ne les chiffre pas. Activez la validation en deux étapes sur votre compte Google.

**Confidentialité** : MistyFile n'a aucun serveur et ne collecte aucune donnée. Voir la [politique de confidentialité](PRIVACY.md).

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
| Un message de Google Drive | Voir le [dépannage de Google Drive](docs/GOOGLE_CLOUD.md#dépannage) |
| L'app PC indique « Le pare-feu Windows bloque MistyFile » | Cliquez sur **Autoriser sur les réseaux privés** (voir [Réseau et ports](#réseau-et-ports)) |
| L'app PC indique « Votre réseau est en profil public » | Si c'est votre réseau à la maison, passez-le en « Privé » ; sinon, utilisez le mode Google Drive |

Le **Journal** (PC et Switch) détaille chaque opération.

### Réseau et ports

**Faut-il ouvrir des ports sur la box ?** Non. En mode Réseau local, la Switch se connecte directement au PC, sur votre réseau, sans passer par Internet. Rien n'est à configurer sur la box : ni redirection de ports, ni UPnP.

**Pourquoi des ports, alors ?** Sur un même réseau, la Switch doit savoir à quelle « porte » du PC s'adresser. L'app PC attend la Switch sur trois ports fixes : 47820 et 47822 (TCP), et 47821 (UDP, pour que la Switch trouve le PC toute seule). Le PC refuse toute connexion qui ne vient pas du réseau local, et n'accepte que les Switch associées.

**Qu'est-ce qui peut bloquer ?** Le pare-feu du PC. Si la Switch n'est pas connectée, l'app PC le vérifie et l'explique sur la page des jeux :
- **Réseau en profil public** : Windows bloque les appareils de ce réseau. Si c'est votre réseau à la maison, passez-le en « Privé » (**Ouvrir les paramètres réseau**, puis les propriétés du réseau). MistyFile ne s'autorise jamais lui-même sur un réseau public.
- **MistyFile bloqué sur le réseau privé** (par exemple après « Annuler » dans la fenêtre du pare-feu) : **Autoriser sur les réseaux privés**. Windows demande l'autorisation d'un administrateur, puis MistyFile ajoute une règle limitée aux réseaux privés et aux appareils du réseau local, jamais Internet.

Un autre pare-feu (celui d'un antivirus) peut aussi bloquer : autorisez-y MistyFile sur le réseau local. Un Wi-Fi qui isole les appareils (réseau invité, certains réseaux publics) empêche aussi la Switch de voir le PC.

Un **VPN** sur le PC (Mullvad, NordVPN, Proton VPN…) bloque souvent le réseau local : activez son réglage « Partage du réseau local » (Mullvad : Paramètres → Paramètres du VPN → Partage du réseau local), ou coupez-le le temps de la synchro. Le mode Google Drive marche avec un VPN.

**Et le mode Google Drive ?** Il n'ouvre aucun port : le PC et la Switch se connectent eux-mêmes à Google en HTTPS, comme un navigateur. Il marche donc sur n'importe quel réseau, même là où le mode Réseau local est bloqué.

## Limites connues

- Une sauvegarde de jeu officiel doit déjà exister sur la Switch, et elle ne peut pas être agrandie.
- Mode Google Drive : les jeux s'ajoutent sur la Switch (le PC ne voit pas ses jeux installés ni sa carte SD).
- Images faites par la Switch : les icônes JPEG « progressives » (rares sur la console) ne sont pas lues ; le jeu garde alors le logo de MistyFile.

---

## Compiler le projet

Récupérez le code avec Git :
```bash
git clone https://github.com/Seraphin91/MistyFile.git
```

### Organisation du code

| Dossier | Contenu |
|---|---|
| `core/` | Code commun PC et Switch : protocole, chiffrement, SHA-256, règles de sécurité, Google Drive (connexion, fichiers, zip), images PNG, QR code, traductions (`core/lang/`) |
| `ui/`, `remote/` | Écrans communs (Dear ImGui) et logique de l'app Switch, dont son mode Google Drive |
| `pc/` | App PC (`pc/gui/`, dont le pare-feu Windows), mode Google Drive, HTTPS (WinHTTP), fausse Switch, faux Google, tests automatiques |
| `switch/` | Partie propre à la Switch : écran, manette, sons, accès aux sauvegardes |
| `compact/`, `3ds/` | App 3DS : interface pour petits écrans, et partie propre à la console |
| `tools/` | Logo source, génération des icônes, création des paquets de release |
| `third_party/` | [Dear ImGui](https://github.com/ocornut/imgui) et [miniz](https://github.com/richgel999/miniz) (zip) |
| `docs/` | Cahier des charges, architecture, guide Google Cloud et captures d'écran |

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

**Google Drive** : le mode Google Drive a besoin d'un identifiant Google Cloud, dans un fichier `google_client.txt` à la racine du projet. Créez-le en suivant [docs/GOOGLE_CLOUD.md](docs/GOOGLE_CLOUD.md), avant de lancer CMake. Ce fichier est ignoré par git : ne le publiez jamais. Sans lui, tout se compile, mais le mode Google Drive reste indisponible.

### App Switch

Il faut [devkitPro](https://devkitpro.org/wiki/Getting_Started) avec le paquet `switch-dev`. Dans le terminal MSYS2 de devkitPro, depuis le dossier du projet :
```bash
cd switch
make
```
Résultat : `switch/MistyFile.nro`.

Pour l'essayer sans retirer la carte SD : appuyez sur **Y** dans le menu homebrew (netloader), puis lancez `nxlink switch/MistyFile.nro`.

### App 3DS

Il faut [devkitPro](https://devkitpro.org/wiki/Getting_Started) avec les paquets `3ds-dev` et `3ds-mbedtls`. Dans le terminal MSYS2 de devkitPro, depuis le dossier du projet :
```bash
cd 3ds
make
```
Résultat : `3ds/MistyFile.3dsx`. Pour l'envoyer sans retirer la carte SD : appuyez sur **Y** dans le Homebrew Launcher, puis lancez `3dslink 3ds/MistyFile.3dsx`.

Pour l'app à installer sur le menu HOME, il faut en plus `makerom` ([Project_CTR](https://github.com/3DSGuy/Project_CTR/releases)) et `bannertool` ([3ds-bannertool](https://github.com/carstene1ns/3ds-bannertool/releases)), dans `3ds/tools/` ou dans le PATH :
```bash
make cia
```
Résultat : `3ds/MistyFile.cia`.

**Musique du menu HOME** (facultative, 3 secondes au plus) : cette commande convertit un MP3, WAV, M4A ou FLAC en `3ds/cia/musique.wav`, utilisé à la compilation suivante. Ce fichier est publié avec le code : ne prenez qu'une musique dont vous avez les droits, et citez son auteur dans [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) si sa licence le demande.
```powershell
powershell -ExecutionPolicy Bypass -File tools\make_banner_sound.ps1 "C:\chemin\musique.mp3"
```
Pour un son à vous seul, jamais envoyé sur GitHub : `3ds/cia/son.wav` (WAV 16 bits stéréo).

### Tests

```powershell
build\mistyfile-selftest.exe C:\test\dossier-vide
build\mistyfile-uitest.exe C:\test\captures
build\mistyfile-uitest-3ds.exe C:\test\captures-3ds
```
- `mistyfile-selftest` : crypto (vecteurs des RFC 4231, 7748, 8439 et 9380), liaison chiffrée, attaques, association, transferts, états, copies, coupures réseau, cache hors ligne, mode Google Drive (avec un faux Google, sans Internet), traductions.
- `mistyfile-uitest` : les vrais écrans PC (modes réseau local et Google Drive) et Switch dessinés sans fenêtre et enregistrés en PNG, et la navigation à la manette.
- `mistyfile-uitest-3ds` : la même chose pour les deux écrans de la 3DS.

Pour tester sans console, `mistyfile-fake-switch.exe` imite la Switch avec un dossier du PC :
```powershell
build\MistyFile.exe --local
build\mistyfile-fake-switch.exe --root C:\test\fausse-switch --ip 127.0.0.1 --loop
```
`--local` limite l'app PC à 127.0.0.1. La variable `MISTYFILE_DATA_DIR` remplace `%APPDATA%\MistyFile`, pour ne pas mélanger les tests avec votre vraie configuration.

### Ajouter une langue

1. Copiez `core/lang/fr.inc` en `core/lang/<code>.inc` (par exemple `de.inc`) et traduisez la deuxième colonne. Les `{0}`, `{1}`… sont remplacés par des valeurs et peuvent changer de place.
2. Ajoutez la langue à `kLanguages` dans `core/i18n.cpp` : code, nom, règle du pluriel, séparateur décimal.
3. Lancez `mistyfile-selftest` : il signale les textes manquants, inutilisés ou dont les `{0}` ne correspondent pas. Il en montre 8 ; avec la variable `MISTYFILE_SELFTEST_ALL=1`, il les montre tous.

Dans le code, les textes sont écrits en anglais : `tr("Settings")`, `trf("Remove \"{0}\"?", name)`, `trn("{0} game", "{0} games", n)`.

### Changer le logo

Remplacez `tools/logo.png`, lancez `tools/make_icons.ps1` (il refait `switch/icon.jpg`, `pc/gui/mistyfile.ico` et `ui/logo_rgba.inc`), puis recompilez.

### Publier une version

1. Mettez le même numéro de version dans `pc/gui/app.hpp` (`kAppVersion`), `pc/gui/mistyfile.rc` (4 endroits), `switch/Makefile` (`APP_VERSION`), `switch/source/main.cpp` (`kVersion`) et `3ds/source/version.hpp` (`kCtrVersion`), et complétez [CHANGELOG.md](CHANGELOG.md). Le script vérifie que tout concorde.
2. Lancez `powershell -ExecutionPolicy Bypass -File tools\package_release.ps1`. Le script compile les trois apps à neuf, lance les tests et prépare dans `dist/` le zip Windows, le `.nro`, le `.cia`, le `.3dsx` et le fichier `SHA256SUMS.txt`. Il s'arrête si `google_client.txt` manque (la release n'aurait pas le mode Google Drive) ou si git ne l'ignore pas.
3. Envoyez le code sur GitHub et marquez la version (ici 1.1.0) :
   ```bash
   git add .
   git commit -m "Version 1.1.0"
   git push
   git tag v1.1.0
   git push origin v1.1.0
   ```
4. Sur GitHub, **Releases > Draft a new release** : choisissez le tag, collez le texte de `dist/<version>/notes.md`, et joignez le zip, le `.nro`, le `.cia`, le `.3dsx` et `SHA256SUMS.txt`.

## Licence

MistyFile est distribué sous licence MIT : voir [LICENSE](LICENSE). Les bibliothèques incluses ont leur propre licence : voir [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

MistyFile n'est ni affilié à Nintendo, ni approuvé par Nintendo. Nintendo Switch, Nintendo 3DS et Nintendo DS sont des marques de Nintendo.
