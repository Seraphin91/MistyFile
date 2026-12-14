# Architecture de MistyFile 0.6 : deux modes, local et Google Drive

Décisions prises le 8 décembre 2026, avant la refonte (branche `refonte`), puis mises à jour avec ce qui est construit en 0.6.0, 0.6.1 et 0.7.0.

## Les deux modes

Au lancement, le PC et la Switch affichent toujours un **accueil** avec deux grandes cases :

| Case | Fonctionnement |
|---|---|
| **Google Drive** (sauvegarde à distance) | Chaque appareil (PC ou Switch) se synchronise avec le Drive, seul. Le PC et la Switch n'ont jamais besoin d'être allumés en même temps, ni sur le même réseau. Plusieurs appareils peuvent partager le même Drive. Aucun port ouvert : seulement des connexions sortantes en HTTPS. |
| **Réseau local** | Le fonctionnement de la 0.5 : le PC et la Switch ouverts en même temps, sur le même réseau. |

- Sur la Switch, le curseur est sur la **dernière case choisie** : un appui sur A suffit.
- Pour revenir à l'accueil : l'entrée **Accueil** de la liste de gauche, ou **B** depuis cette liste.
- Le PC garde son service local actif quel que soit l'écran affiché : une Switch en mode local peut toujours s'y connecter. Si une Switch demande à s'associer, le PC passe tout seul en mode local pour afficher le code.

## Une liste de jeux par mode

Les deux modes ne partagent **aucune donnée de jeu** : chacun a sa liste, ses identifiants et ses réglages de synchronisation. Modifier, retirer ou abîmer l'une ne peut pas toucher l'autre.

| | Mode Réseau local | Mode Google Drive |
|---|---|---|
| PC | `config.ini` (contrôleur) | `drive_games.json` (dossier de données du PC) |
| Switch | la liste du PC (connecté) | `sdmc:/config/MistyFile/drive_games.json` |

- Format commun aux deux appareils : `core/drive_list` (JSON, `mistyfile: 1`). Par jeu : identifiant (16 caractères hexadécimaux), nom, emplacement sur la Switch, dossier PC (PC seulement), empreinte de la dernière synchro avec le Drive, origine de cette synchro, copies à garder.
- Réglages propres au mode Drive, dans la liste : « Demander avant de remplacer » et « Vérifier les jeux à l'ouverture ». Les réglages de l'app (langue, nom du PC, taille du texte, copies par défaut) restent communs.
- Fichier illisible : jamais écrasé. Il est renommé `drive_games.json.damaged`, la liste repart vide et le Journal le signale. Écriture atomique (fichier temporaire, puis renommage).
- Sur le PC, les jeux s'ajoutent depuis le Drive (envoyés par la Switch). L'icône d'un jeu du mode local de même emplacement est empruntée, en lecture seule, quand le Drive n'en a pas.
- Copies de sécurité du PC en mode Drive : dans leur propre dossier, `backups/Google Drive/<nom>_<id>`.
- Un jeu présent sur le Drive mais pas dans la liste s'affiche « Seulement sur Google Drive » (identifiant provisoire, jamais enregistré). L'ajouter (dossier PC choisi, ou « Ajouter à cette Switch ») le met dans la liste.

## Mode Google Drive

### Connexion
- Méthode « appareil » de Google (OAuth 2.0 pour appareils à saisie limitée) : l'app affiche un code, l'utilisateur le saisit sur `google.com/device` depuis son téléphone ou son navigateur. Un seul identifiant d'app pour le PC et la Switch (type « Téléviseurs et périphériques à entrée limitée »).
- Droit demandé : `drive.file` uniquement. MistyFile ne voit que les fichiers qu'il a créés, jamais le reste du Drive. Si l'utilisateur décoche l'accès au Drive sur la page de Google, l'autorisation est rendue aussitôt et la connexion refusée.
- **On reste connecté** : le jeton de renouvellement est gardé chiffré. PC : `google.ini`, chiffré par Windows (DPAPI, seul format accepté). Switch : `google_account.txt` sur la carte SD, chiffré (ChaCha20-Poly1305) avec une clé tirée du numéro de série de la console, jamais écrit sur la carte. **Se déconnecter** l'efface et l'annule auprès de Google.
- L'identifiant client vient de `google_client.txt` (jamais publié, ignoré par git), lu à la compilation : par CMake pour le PC (`build/generated/google_client.h`), par le Makefile pour la Switch (`switch/build/google_client.h`, script `switch/google_client.sh`). Le format est vérifié, les valeurs ne sont jamais affichées. Les versions publiées l'ont déjà : l'utilisateur n'a rien à configurer. Sans ce fichier, tout se compile et la page « Compte Google » explique quoi faire.
- Le projet Google Cloud doit être en production (en mode test, Google déconnecte au bout de 7 jours). Guide pour la personne qui publie MistyFile : [GOOGLE_CLOUD.md](GOOGLE_CLOUD.md).

### Organisation sur le Drive
```
MistyFile/                                   étiquette mf=root ; keep = copies gardées (0.9.0)
  switch/                                    mf=platform, platform=switch (0.7.0 ; 3DS plus tard à côté)
  <nom du jeu>/                              mf=game, key, keep (0.9.0) ; description = fiche du jeu (JSON)
    <nom du jeu>.zip                         mf=save : save actuelle
    <nom du jeu> (<aaaa-mm-jj hh.mm>).zip    mf=old : versions précédentes
    icon.png                                 mf=icon, key, hash : image du jeu (0.7.0)
```
- **Un zip par save** : un seul fichier par transfert, remplacement d'un coup, compression. Il s'ouvre aussi à la main en cas de besoin.
- **Tout se repère par les propriétés cachées** (`appProperties`), jamais par le nom ou la place : renommer ou déplacer un dossier dans le Drive ne casse rien. Au prochain envoi, le dossier reprend le nom du jeu.
- **Clé d'un jeu** : SHA-256 de `official/<title id>/<user id>` ou de `sd/<dossier de la carte SD>`, en minuscules. Le même jeu a donc la même clé sur tous les appareils.
- **Fiche du jeu** (description du dossier, 8 Ko au plus) : nom, emplacement sur la Switch (title ID et utilisateur, ou dossier de la carte SD), noms du jeu et de l'utilisateur. Elle est vérifiée comme une demande venue du réseau. Le dossier du PC n'y est pas : il est propre à chaque PC.
- **Propriétés d'une save** : empreinte SHA-256 de son contenu (le même calcul que `hashDir`, sur les fichiers décompressés), nombre de fichiers, taille, date, origine et nom de l'appareil. **Une seule requête de liste** donne l'état de tous les jeux.
- Deux dossiers pour le même jeu (créés en même temps par deux appareils) : le plus ancien compte. Deux saves actuelles : la plus récente compte, l'autre devient une ancienne version.

### Images des jeux (0.7.0, 0.8.0)
- **Une image par jeu** : `icon.png` dans le dossier du jeu, propriété `hash` = SHA-256 du fichier. La version affichée est faite des 8 premiers chiffres de l'empreinte (jamais 0). Une image changée remplace le contenu du même fichier (même identifiant) : jamais deux images, et si deux appareils en créent en même temps, la plus récente compte.
- **La Switch les fait** (0.8.0) : pour chaque jeu de sa liste, quand il n'y a d'image ni ici ni sur le Drive, ou quand l'utilisateur en choisit une (`iconSource` / `iconSend` dans `drive_games.json`). Recherche commune avec le mode local (`core/game_icon`) : jeu officiel, forwarder du même nom, `.nro` rangé avec la save, ou la source choisie (`title:<id>`, `nro:<chemin>`) ; rien trouvé : `auto-none`, plus cherché. JPEG décodé par `core/jpeg`, réduit à 256 x 256, mis en PNG. Gardée tout de suite sur la carte SD (128 x 128), puis envoyée dès que la save est sur le Drive (le PNG attend en mémoire, sinon il est refait : même résultat, même empreinte). Une image choisie remplace celle du Drive ; sinon celle du Drive (autre appareil) est reçue.
- **Le PC les reçoit et les garde** (`%APPDATA%\MistyFile\drive_icons\<clé>-<version>.png`) et les affiche en premier, même si le Drive ne les a plus. L'image d'un jeu du mode local au même emplacement (même clé) n'est envoyée que si le Drive n'en a pas, ou si elle a changé sur le PC depuis la dernière fois (version notée dans `drive_games.json`, champ `icon` ; jamais envoyée d'ici alors que le Drive en a une : celle du Drive est gardée). Après un envoi, le PC garde aussi ce PNG comme image du Drive.
- **La Switch reçoit** les images nouvelles ou changées (sauf celles choisies ici et pas encore envoyées) : décodées, réduites à 128 x 128 et gardées sur la carte SD (`dicon_<clé>.rgba`, liste dans `drive_icons.txt`), lues au premier affichage seulement. Toutes les écritures sur la carte SD se font sur le fil de l'interface.
- **JPEG fait maison** (`core/jpeg`, 0.8.0) : « baseline » seulement (le format des icônes de la console), 8 bits, gris ou YCbCr, sous-échantillonnages 1 à 4, tables 8 ou 16 bits, intervalles de reprise. Chaque marqueur et chaque code de Huffman est vérifié ; progressif, arithmétique et sans perte sont refusés. Testé face au décodeur de Windows (écart moyen d'environ 1 sur 255) et avec des fichiers abîmés au hasard.
- **PNG fait maison** (`core/png`, compression miniz) : le décodeur ne lit que ce que MistyFile écrit (RGB ou RGBA 8 bits, sans entrelacement), vérifie chaque taille et chaque filtre, refuse plus de 1024 x 1024. Le fichier est limité à 1 Mo et son empreinte vérifiée avant le décodage.
- Les images passent après les statuts (qui s'affichent sans les attendre). Un échec est sans gravité : l'image est redemandée à la vérification suivante. Les images d'un jeu qui n'est plus nulle part sont effacées après une vérification, toutes celles du compte à la déconnexion.

### Qui est le plus récent
Comme en mode local, sans comparer de dates (les horloges ne sont pas fiables). Chaque appareil compare trois empreintes :
- celle de sa save ;
- celle de la save actuelle sur le Drive ;
- celle de sa dernière synchro avec le Drive (`hash` du jeu dans sa liste Drive).

Résultat : à jour, plus récente ici (à envoyer), plus récente sur le Drive (à recevoir), ou conflit. Chaque synchro relit d'abord le Drive. Avant d'envoyer, le jeu est relu une dernière fois : si un autre appareil a envoyé entre-temps (pendant la compression, par exemple), rien n'est envoyé et l'état affiché devient celui du Drive, souvent un conflit.

### Envoi et réception
- **Envoi** : la save est compressée dans un fichier temporaire (PC : `%TEMP%\MistyFile`, dossier verrouillé ; Switch : `sdmc:/config/MistyFile/drive-tmp`, vidé au premier usage) ; l'empreinte est calculée pendant la compression. Une save déjà identique sur le Drive n'est pas renvoyée. Au-delà de 5 Mo, l'envoi part par morceaux de 16 Mo et reprend là où il s'était arrêté après une coupure.
- **Réception** : téléchargement dans un fichier temporaire (taille annoncée contrôlée), décompression avec les règles des données reçues du réseau (noms dangereux refusés, nombre de fichiers et taille limités ; programmes refusés sur le PC), empreinte vérifiée, save vide refusée. Ensuite, comme en mode local : copie de sécurité de l'ancienne save, puis remplacement.
- Erreurs passagères (429, 5xx) : jusqu'à 5 nouvelles tentatives (3 pour une coupure réseau), attente de 1 à 16 s avec une part de hasard. Un jeton expiré est renouvelé une fois, sans rien demander.

### Copies de sécurité
- Nombre choisi **par jeu** (le réglage général sert de valeur par défaut).
- Avant chaque remplacement, l'ancienne save est gardée : sur l'appareil qui reçoit et, en mode Drive, comme ancienne version sur le Drive.
- Mode Drive (0.9.0) : deux réglages séparés. Les copies de l'appareil (carte SD de la Switch, dossier du PC) restent propres à chacun. Les anciennes versions sur le Drive suivent un réglage **enregistré sur le Drive** (propriété `keep` du dossier `MistyFile`, et du dossier d'un jeu pour un nombre propre à lui ; 0 à 100, une autre valeur est ignorée ; 10 sans réglage) : le même sur tous les appareils. L'envoi relit ce réglage en même temps que l'état du jeu, juste avant d'envoyer : un changement fait ailleurs compte aussitôt. Le changer ne supprime rien tout de suite : le ménage se fait au prochain envoi.
- Quand le maximum est atteint, la **plus ancienne** copie est supprimée. Un échec de ce ménage n'annule pas l'envoi : il est refait la fois suivante.
- « Supprimer de Google Drive » met le dossier du jeu (et ses saves) dans la corbeille du Drive, récupérable 30 jours.

## 3DS et DS

Objectif : les saves des jeux 3DS et des jeux DS lancés sur une 3DS, dans les deux modes, sur **tous les modèles** (3DS, 2DS, New ou non).

### Ce que voit l'utilisateur
- PC : accueil (Google Drive ou Réseau local), puis **choix de la console** (Switch, ou 3DS / DS), puis la liste de cette console seulement.
- Switch et 3DS : pas de choix, chaque app ne montre que ses jeux.
- Google Drive : `MistyFile/switch`, `MistyFile/3ds` et `MistyFile/nds`, un dossier par machine.

### Vocabulaire du code (`core/platform.hpp`)
- `Platform` : la machine du jeu (`Switch`, `Ctr` pour la 3DS, `Nds`), donc son dossier sur le Drive.
- `Console` : la partie ou l'app (`Switch`, `N3ds`). Les jeux `Ctr` et `Nds` vont tous les deux dans `N3ds`.

### Les saves
| | Sur la console | Sur le PC |
|---|---|---|
| Jeu 3DS | archive de save du jeu, une pour la cartouche et une pour le jeu installé : pas d'utilisateurs | un dossier, au même format que celui d'un émulateur : `.../title/<haut>/<bas>/data/00000001` |
| Jeu DS | **un fichier** `.sav` sur la carte SD (TWiLight Menu++, nds-bootstrap) | **un fichier** `.sav` |

- Toutes les saves DS sont souvent dans le même dossier : seul le fichier choisi est lu ou remplacé, jamais ses voisins. Pendant le transport (réseau ou zip), il s'appelle toujours `save.sav` (`agent::kSingleFile`) ; chaque appareil garde son propre nom de fichier. Une save DS reçue avec un autre fichier, ou de plus de 64 Mo, est refusée.
- **Cartouche et jeu installé** : `Location::card`. Le même jeu peut être deux fois dans la liste, avec deux saves : clés, copies de sécurité et dossiers du Drive sont à part (`title/<id>/card`, `3ds_<id>_card`, « <nom> (cartridge) »). Un emplacement sans `card` est toujours le jeu installé : l'un n'est jamais lu ou écrit à la place de l'autre. Cartouche absente : le jeu est `Busy`, comme un jeu ouvert sur la Switch, donc aucune copie (pas de changement de protocole). L'app 3DS regarde le lecteur deux fois par seconde (`ConsoleApp::watchCartridge`) et vérifie de nouveau les jeux concernés. La save d'une cartouche DS n'est pas prise en charge : `Host::cartridge()` la signale déjà.
- Dossier d'un émulateur 3DS : un niveau trop haut contient les jeux installés, il est donc refusé.

### Compatibilité avec la 1.0.0
- Clé d'un jeu Switch sur le Drive : inchangée. Clés des autres : préfixe `3ds-` ou `nds-`. La 1.0.0 ne les reconnaît pas et les ignore, sans rien modifier.
- `drive_games.json` : la partie Switch garde ses champs ; les réglages de la partie 3DS sont dans un objet `"3ds"` à part.
- Protocole réseau : les lignes d'un jeu Switch sont identiques ; la machine n'est ajoutée que pour un jeu 3DS ou DS.

### Sur le PC
- Mode local : un contrôleur et un serveur **par console**, en même temps. La 3DS a ses ports (47830 TCP, 47831 UDP, 47832 TCP) et son dossier (`%APPDATA%\MistyFile\3ds` : jeux, associations, images, copies de sécurité). Nom du PC, langue, taille du texte et nombre de copies sont les mêmes dans les deux parties.
- Mode Google Drive : un seul compte et une seule liste ; `CloudModel::setConsole` choisit la partie montrée.
- Textes : ils disent tous « Switch ». `i18n::ConsoleScope` met « 3DS » à la place dans la partie 3DS : rien n'est écrit ni traduit deux fois.

### App 3DS
Dossier `3ds/` (la console) et dossier `compact/` (l'app elle-même, compilée aussi sur PC pour les tests). Pas de Dear ImGui : deux petits écrans (400×240 en haut, 320×240 tactile en bas) ont leur propre interface. En haut, ce qu'il faut savoir ; en bas, ce qu'on peut faire, au stylet ou aux boutons.
- **Code partagé avec la Switch, écrit une seule fois** : `remote/remote_model` (mode local), `remote/drive_model` (mode Drive), `remote/pc_link` (recherche du PC, association, fichier des PC connus), `ui/texts` (états, explications, dates). `remote/console_host.hpp` est ce que `DriveModel` demande à une console : la Switch et la 3DS le remplissent chacune à leur façon.
- `compact/console_app` : liaison avec le PC, reconnexion, choix du mode, réglages. `compact/ui` et `compact/ui_pages` : les pages. `compact/canvas.hpp` : le dessin demandé à la machine (rectangles, disques, texte, images). Un autre petit écran n'aurait que ce fichier et un `Host` à remplir.
- `3ds/source/ctr_fs` : carte SD et saves, par le service FS directement. `ctr_titles` : jeux installés et cartouche, noms et images (`core/ds_media`). `backend` : lecture, remplacement, copies de sécurité. `https_ctr` : TLS 1.2 avec mbedTLS, parce que le module SSL de la console est trop ancien pour Google ; certificats racine dans `roots.inc`, vérification obligatoire (autorité, nom, dates). `canvas_ctr` : citro2d, avec la police de la console.
- Remplacer la save d'un jeu 3DS : fichiers reçus sur la carte SD et vérifiés, copie de sécurité vérifiée, save vidée puis écrite, `commit`, save rouverte et relue. Si l'empreinte diffère, la copie de sécurité est remise. Rien n'est définitif avant `commit`. Pendant ce temps, ni menu HOME ni veille.
- « Secure value » : un jeu installé peut refuser une save restaurée, car la console garde à part un numéro qui change à chaque sauvegarde. Ce numéro est effacé après l'installation ; il est recréé au prochain lancement du jeu.
- Processeur 32 bits et lent : Poly1305 a une version 32 bits (`poly1305For32Bits`, comparée à l'autre dans les tests). Fichiers lus par morceaux, jamais une save entière en mémoire. Lettres réduites une seule fois à leur taille, sans passer par le lissage de la puce graphique.
- Sur la carte SD, comme sur la Switch : l'autorisation Google est chiffrée avec une clé liée à la console ; les clés d'association au PC (`pcs.txt`) sont en clair.
- **Fermeture** : le menu HOME, le bouton d'alimentation et START ferment tout de suite. Quand la console ferme l'app, elle lui a déjà repris l'écran : ni `C3D_FrameSync()`, ni dessin, ni clavier après `aptShouldClose()`, sinon la console attend sans fin. `net::cancelWaits()` fait échouer toutes les attentes du réseau (connexion, réponse, TLS) par tranches de 50 ms. START revient au menu HOME (`aptClearChainloader`), pas au Homebrew Launcher. Rien n'est réglé pour toute la console (pas de `ndm:u`).
- Sur une vraie 3DS, après une connexion non bloquante, `SO_ERROR` peut encore dire « en cours » (-26) et `poll()` attendre jusqu'au bout : `net::connectWithin` refait `connect()` pour savoir. Les émulateurs ne le montrent pas.
- Échec de connexion : `net::ConnectFail` dit pourquoi (refusé, délai écoulé), et `pc_link` (`Options::explain`) le traduit : MistyFile fermé sur le PC, app PC sans partie 3DS (1.0.0 : seul le port de la Switch répond), ou aucune réponse. L'adresse tapée ne répond pas : recherche automatique ensuite.
- **Tests** : `mistyfile-uitest-3ds` dessine les vrais écrans sans console (les deux modes, deux langues, textes qui dépassent). `make TEST=1` fait `MistyFileTest.3dsx`, qui essaie l'app dans un émulateur contre un vrai serveur PC (`mistyfile-uitest-3ds --serve <carte SD> <dossier>`). Il remplace des saves : il refuse de tourner sans la carte SD préparée par ce serveur. `make TEST=start` et `make TEST=home` font la vraie app, qui se ferme toute seule et note le temps de fermeture (`3ds/test/exit/`).
- **App installée** (`make cia`, dossier `3ds/cia`) : le même programme que le `.3dsx`, title ID `000400000F4D4600`. Elle n'a que les services, fonctions et droits écrits dans `mistyfile.rsf` : un nouveau service ou un nouvel accès aux fichiers doit y être ajouté, sinon il est refusé sur la console, alors que les émulateurs laissent tout passer. Aucun droit sur la mémoire interne. Elle n'a pas de save à elle, donc elle n'apparaît pas dans la liste des jeux. L'essai (`make cia TEST=1`) a son propre title ID.
- **Bannière** (`3ds/cia/banner.cgfx`, faite par `tools/make_banner.py`) : une plaque en volume, le logo et le nom en relief des deux côtés. Le menu HOME la fait tourner lui-même. Le script part du modèle plat de bannertool et ne change que la forme, l'image, l'encombrement et le réglage « toujours face à l'écran » ; il s'arrête si ce modèle n'est plus celui attendu. Limites du menu HOME : 512 Ko pour le modèle, 3 secondes de son en stéréo.
- **Son de la bannière**, dans cet ordre : `3ds/cia/son.wav` (personnel, ignoré par git), `3ds/cia/musique.wav` (publié, fait par `tools/make_banner_sound.ps1`), `3ds/cia/silence.wav`. Le script de release n'utilise jamais `son.wav`.
- Pas encore : données supplémentaires des jeux (« extdata »), saves dans les cartouches DS, DSiWare, console virtuelle, image choisie à la main.

## Sécurité
- HTTPS partout, certificats vérifiés : par Windows (WinHTTP) sur le PC ; sur la Switch, par le service SSL de la console (autorité, nom de l'hôte et dates). Les adresses contactées sont fixes ; l'adresse d'envoi par morceaux donnée par Google doit commencer par `https://www.googleapis.com/upload/`. La page ouverte dans le navigateur doit être une page de `google.com` en HTTPS.
- Droit `drive.file` : un jeton volé ne donne accès qu'aux saves MistyFile.
- Contenu reçu du Drive vérifié comme en mode local : chemins des fichiers du zip, programmes et scripts refusés sur le PC, taille maximale, empreinte contrôlée après l'écriture.
- Tout ce que renvoie Google est vérifié avant usage : identifiants de fichiers (lettres, chiffres, `-` et `_`), jetons, codes, textes coupés proprement et sans caractères de contrôle.
- Les garde-fous des dossiers du PC restent les mêmes.

## Réseau local et pare-feu
- Le PC attend la Switch sur trois ports fixes du réseau local : 47820 (TCP, transferts), 47821 (UDP, recherche du PC) et 47822 (TCP, commandes de la Switch). La Switch se connecte au PC : rien n'est à ouvrir sur la box, et le PC refuse ce qui ne vient pas du réseau local.
- Seul le pare-feu du PC peut bloquer. En mode local, tant que la Switch n'est pas connectée, l'app PC lit sa configuration (`pc/gui/firewall_win`, API `INetFwPolicy2`, en lecture seule, hors du fil de l'interface, toutes les 15 s) : profils réseau actifs, pare-feu actif, règles entrantes de ce programme (ou de tous les programmes sur le port 47822 ; les règles des apps du Microsoft Store, liées à un paquet, sont ignorées), action par défaut. Un blocage l'emporte toujours sur une autorisation.
- Réseau public : l'app propose d'ouvrir les paramètres réseau de Windows (passer en « Privé »). MistyFile ne s'autorise jamais lui-même sur un réseau public.
- Bloqué sur le réseau privé : « Autoriser » relance `MistyFile.exe --allow-local-network` en administrateur (fenêtre de Windows). Cette instance, sans fenêtre, ne fait que ceci, par l'API COM (aucune ligne de commande construite) : les blocages entrants de ce programme sur les réseaux privés et de domaine ne gardent que les réseaux publics, puis la règle « MistyFile (local network) » autorise ce programme en entrée sur les réseaux privés et de domaine, depuis le sous-réseau local seulement.

## Fils et verrous
- **PC** : le mode Drive a **un fil de travail** et une file de tâches (connexion, vérification, synchro, suppression). L'interface ne fait jamais de réseau : elle reçoit les résultats par messages, traités à chaque image. La configuration n'est lue et écrite que par le fil de l'interface ; le fil de travail reçoit des copies. `pcSaveMutex()` : un seul verrou pour tout le processus, pris pour lire, compresser ou remplacer une save du PC, en mode local comme en mode Drive.
- **Switch** : `DriveModel` (dans `remote/`) a lui aussi son fil de travail. Il démarre à l'entrée dans le mode Drive (état remis à zéro) et s'arrête au retour à l'accueil : le mode local et le mode Drive n'utilisent jamais les sauvegardes de la console en même temps. Un verrou garde l'accès aux sauvegardes de la console ; la restauration d'une copie de sécurité le prend aussi. La barre d'avancement d'une copie avec le Drive est dessinée par le fil de l'interface seulement.
- Quitter pendant un transfert l'annule proprement : entre deux morceaux, et toutes les 100 ms pendant une attente avant un nouvel essai.

## Technologies
| Besoin | PC | Switch |
|---|---|---|
| HTTPS | WinHTTP (inclus dans Windows) | service SSL de la console (libnx) + petit client HTTP/1.1 (`core/http1`) |
| Zip | miniz 3.1.2 (MIT) | miniz |
| JSON | petit lecteur JSON intégré (`core/json`) | le même |

## Organisation du code
- `core/google` : connexion par code et client Google Drive (liste, envoi simple ou par morceaux, téléchargement, renommage, corbeille).
- `core/cloud` : la façon de ranger MistyFile sur le Drive (clés, fiches des jeux, saves et anciennes versions).
- `core/drive_list` : la liste de jeux du mode Drive (format, vérifications), commune au PC et à la Switch.
- `core/zip`, `core/json`, `core/http`, `core/http1` : zip en flux, lecteur JSON, interface HTTP commune, client HTTP/1.1 (Switch).
- `pc/http_win` : HTTPS par WinHTTP. `pc/cloud_model` : le « modèle Drive » du PC, qui branche le mode Drive sur les mêmes écrans que le mode local.
- `remote/drive_model` : le « modèle Drive » de la Switch (compilé aussi sur PC pour les tests). `switch/source/https_nx` : TLS par le service SSL de la console.
- `ui/` : les écrans communs, avec leurs textes propres au mode Drive (PC et Switch). `ui/google_page` : la page « Compte Google », avec le QR code de l'adresse de Google.
- `core/qr` : QR code (mode octets, correction M, versions 1 à 10), vérifié par un lecteur indépendant dans les tests. `core/png` : images PNG des jeux échangées par le Drive. `core/jpeg` : icônes JPEG de la console. `core/game_icon` : recherche de l'image d'un jeu (mode local par le réseau, mode Drive sur la Switch).
- `pc/gui/firewall_win` : pare-feu Windows (détection, autorisation).
- `pc/fake_google.hpp` : faux Google (connexion, Drive v3, pannes programmées) pour les tests, sans Internet. Les tests (`mistyfile-selftest`, `mistyfile-uitest`) font tourner le mode Drive du PC et de la Switch contre ce faux Google, avec des listes séparées.

## Étapes
1. Accueil à deux cases ; copies de sécurité réglables par jeu. **Fait (0.5.1).**
2. Mode Drive sur le PC. **Fait (0.6.0).**
3. Mode Drive sur la Switch, une liste de jeux par mode, identifiant Google intégré, pare-feu Windows. **Fait (0.6.1).**
4. QR code sur la page de connexion (PC et Switch), images des jeux partagées par le Drive. **Fait (0.7.0).**
5. Images faites par la Switch en mode Drive, retrait avec effacement du Drive, jeux ajoutés sur la Switch. **Fait (0.8.0).**
6. Copies de sécurité du mode Drive en deux réglages : celles de l'appareil, et celles du Drive, partagées par tous les appareils. **Fait (0.9.0).**
7. Petits sons de l'interface sur la Switch (`ui/sound` : sons calculés et détection des actions, `switch/source/nx_sound` : moteur audio audren), réglage « Sons de l'interface ». **Fait (0.10.0).**
8. Version 1.0.0 : relecture de la sécurité et de ce qui est publié, lecture des saves plus rapide sur la Switch (sans le tampon de 1 Ko de stdio), liste du Drive remplie jeu par jeu. **Fait (1.0.0).**
9. 3DS et DS sur le PC et sur le Drive (choix de la console, parties séparées). **Fait (1.1.0).**
10. App 3DS, mode Réseau local. **Fait (1.1.0, version d'essai).**
11. App 3DS, mode Google Drive. **Fait (1.1.0, version d'essai).**
12. Plus tard : messages sans connexion, historique consultable depuis l'app.
