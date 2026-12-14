# Journal des versions

Les numéros suivent le [versionnage sémantique](https://semver.org/lang/fr/). Le PC et la console doivent toujours avoir la même version.

## [1.1.1] - 2026-12-14

### Corrections
- **3DS : une sauvegarde reçue était refusée à tort** (« Sauvegarde trop volumineuse […] pour l'espace de la 3DS (444 o) »), en réseau local comme avec Google Drive. La console ne donne pas cette place en octets ; l'app ne s'y fie plus.
- 3DS : si l'écriture d'une sauvegarde échoue, le message donne le code d'erreur de la console. Comme avant, l'ancienne sauvegarde est remise en place.

L'app PC et l'app Switch ne changent pas, à part leur numéro de version.

## [1.1.0] - 2026-12-14

La 3DS et les jeux DS arrivent, en version d'essai. Gardez une copie de vos sauvegardes importantes (par exemple avec Checkpoint) avant le premier essai.

### Fonctionnalités
- **App 3DS (version d'essai)**, pour tous les modèles de 3DS et de 2DS, en réseau local et avec Google Drive. Jeux 3DS et jeux DS (fichiers `.sav` de TWiLight Menu++ et nds-bootstrap) dans la même liste.
- **3DS : installation sur le menu HOME** (`MistyFile.cia`), avec une icône et une bannière en 3D qui tourne. Le `.3dsx` du Homebrew Launcher reste disponible ; les deux partagent leurs réglages.
- **3DS : cartouche et dématérialisé séparés.** Le même jeu peut être deux fois dans la liste, avec deux sauvegardes, et chacun est marqué « Cartouche » ou « Dématérialisé », sur la 3DS comme sur le PC. Sans sa cartouche, un jeu reste dans la liste avec « Insérez la cartouche » et ne peut pas être copié.
- **PC : choix de la console** après l'accueil, Switch ou 3DS / DS. Chaque partie a sa liste de jeux. Sur Google Drive, les nouveaux jeux sont rangés dans les dossiers `3ds` et `nds`.

### Compatibilité
- Switch : le protocole et les fichiers du Drive ne changent pas. Mettez quand même la même version des deux côtés.
- La 3DS a besoin de l'app PC en 1.1.0.

### Pas encore possible sur 3DS
- Données supplémentaires de certains jeux (« extdata »), sauvegardes des cartouches DS, DSiWare et console virtuelle.

## [1.0.0] - 2026-12-11

Première version stable. Elle reprend tout ce qui précède, plus ce qui suit (la 0.10.0 n'a pas été publiée à part).

### Fonctionnalités
- **Petits sons de l'interface sur la Switch**, des clics doux dans l'esprit des menus de la console :
  - petit clic net quand le curseur bouge ;
  - clic feutré pour **A** (ouvrir, valider), plus sourd pour **B** (retour, annuler) ;
  - petit coup sur du bois quand rien ne bouge : bord d'une liste ou d'une page, **A** sur un élément grisé ;
  - deux notes claires qui montent quand une copie est terminée, deux coups sourds quand elle a échoué.
- Les sons sont originaux, calculés par l'app au lancement (aucun fichier son ajouté), et suivent le volume de la console.
- Nouveau réglage **Paramètres → Cette Switch → Sons de l'interface** (activés par défaut), gardé sur la carte SD.

### Améliorations
- **Actualisation plus rapide sur la Switch**, dans les deux modes : les sauvegardes sont lues par morceaux de 64 Ko au lieu de 1 Ko, soit jusqu'à 64 fois moins d'appels au système de fichiers de la console. Les sauvegardes reçues sont aussi écrites par plus gros morceaux.
- Mode Google Drive, Switch : pendant **Actualiser**, chaque jeu affiche son état dès qu'il est vérifié, au lieu d'attendre le dernier. La barre du bas indique le jeu en cours.

### Confidentialité
- Le journal n'affiche plus l'adresse du compte Google après la connexion : une capture d'écran du journal (pour signaler un problème, par exemple) ne la montre plus. Elle reste visible sur la page **Compte Google**.

### Changements
- L'app PC ne fait pas de son.
- Le protocole ne change pas : une Switch en 1.0.0 marche avec un PC en 0.9.0. Mettez quand même la même version des deux côtés.

## [0.9.0] - 2026-12-08

### Fonctionnalités
- **Copies de sécurité du mode Google Drive en deux réglages séparés**, dans les Paramètres et dans la page de chaque jeu :
  - **« Copies sur cette Switch (carte SD) »** sur la Switch, **« Copies sur ce PC »** sur le PC : les copies gardées sur l'appareil avant chaque réception, propres à chaque appareil ;
  - **« Copies sur Google Drive »**, juste en dessous : les anciennes versions gardées sur le Drive avant chaque envoi. Ce réglage est **enregistré sur le Drive** : c'est le même sur la Switch et sur tous vos PC. Le changer sur un appareil le change partout (visible sur les autres après **Actualiser**).
- Un nombre propre à un jeu est possible pour chacun des deux, aussi pour un jeu seulement sur Google Drive.
- Sur le Drive, 10 anciennes versions sont gardées par défaut. Un nouveau nombre s'applique au prochain envoi (rien n'est supprimé tout de suite).

### Changements
- Avant, en mode Google Drive, un seul nombre réglait les copies de l'appareil et celles du Drive. Les copies de l'appareil gardent votre réglage ; celles du Drive repartent de 10 (à changer une fois, sur n'importe quel appareil).
- Le mode Réseau local ne change pas.

### Sécurité et fiabilité
- Nombre de copies lu sur le Drive vérifié (0 à 100, sinon ignoré), et relu juste avant chaque envoi, avec l'état du jeu : un changement fait sur un autre appareil compte aussitôt.
- Deux appareils qui commencent en même temps sur un Drive vide ne créent plus les dossiers `MistyFile` et `switch` en double.
- Images JPEG : un fichier qui répète une partie de l'image est refusé, ce qui borne le travail du décodeur face à un fichier piégé.

## [0.8.1] - 2026-12-08

### Corrections
- Mode Réseau local, PC : « Adresse IP du PC » ne montre plus que l'adresse locale (vraie carte Wi-Fi ou Ethernet). Les adresses des VPN (Mullvad, WireGuard, OpenVPN…) et des cartes virtuelles n'apparaissent plus : la Switch ne peut pas joindre le PC par elles.

### Documentation
- README : un VPN sur le PC (par exemple Mullvad) peut bloquer le réseau local ; activer son réglage « Partage du réseau local » pour le mode Réseau local.

## [0.8.0] - 2026-12-08

### Fonctionnalités
- **Images des jeux faites par la Switch en mode Google Drive**, sans le PC ni le mode Réseau local : dès qu'un jeu est ajouté, la Switch prend l'icône du jeu officiel, celle d'un forwarder installé du même nom, ou celle d'un `.nro` rangé avec la save (comme en mode Réseau local). L'image part sur le Drive avec la save.
- **Choisir l'image sur la Switch en mode Google Drive** : ligne « Icône » de la page du jeu (automatique, jeu ou forwarder installé, fichier `.nro`), et ligne « Forwarder (optionnel) » à l'ajout d'un jeu. L'image choisie remplace celle du Drive, puis arrive sur les PC.
- **Chaque appareil garde sa copie des images** : le PC garde l'image reçue du Drive et l'affiche en premier, même si le Drive ne l'a plus. L'image d'un jeu du mode Réseau local du PC ne part sur le Drive que si le jeu n'en a pas encore, ou si elle est changée sur le PC.
- **Retirer un jeu en mode Google Drive** (PC et Switch) : trois choix, **Annuler**, **Retirer de la liste** (rien n'est effacé) ou **Effacer aussi de Google Drive** (save, anciennes versions et image dans la corbeille du Drive, pour tous les appareils).
- PC en mode Google Drive : la page « Ajouter un jeu » devient **« Comment ajouter un jeu ? »**. Les jeux s'ajoutent sur la Switch ; le PC les trouve sur le Drive (« Seulement sur Google Drive ») et leur choisit un dossier.
- Mode Google Drive : **Vérifier** devient **Actualiser** (et **Tout actualiser**).

### Sécurité
- Images JPEG de la console lues par un décodeur écrit pour MistyFile (aucune nouvelle bibliothèque) : tout est vérifié, un fichier abîmé ou trafiqué est refusé, jamais lu hors limites. Testé face au décodeur de Windows.

## [0.7.0] - 2026-12-08

### Fonctionnalités
- **QR code sur la page « Compte Google »**, sur le PC et sur la Switch : scannez-le avec un téléphone pour ouvrir directement la page de Google, puis saisissez le code affiché.
- **Images des jeux partagées par Google Drive** : l'image d'un jeu sur le PC (celle du jeu du mode Réseau local au même emplacement sur la Switch) part sur le Drive à la vérification ou à la synchronisation suivante. Elle s'affiche ensuite sur la Switch et sur les autres PC en mode Google Drive, après leur vérification. Une image changée sur le PC est remplacée sur le Drive (jamais en double), puis sur la Switch.
- La Switch garde les images reçues sur la carte SD (`sdmc:/config/MistyFile/dicon_*.rgba`, 128 x 128) : elles restent affichées hors ligne.
- **Nouveau rangement sur le Drive** : `MistyFile/switch/<jeu>/` (de la place pour d'autres consoles plus tard). Les dossiers de jeux déjà sur le Drive y sont déplacés tout seuls à la vérification suivante, sans rien renvoyer.
- Page « Compte Google » du PC : l'adresse de la page de Google est un lien (clic : elle s'ouvre dans le navigateur), et un bouton **Copier** suit l'adresse et le code.

### Sécurité
- Les images passent par le Drive en PNG et sont vérifiées avant d'être affichées : empreinte SHA-256, 1 Mo au plus, format contrôlé (un fichier abîmé ou trafiqué est refusé, jamais lu hors limites).
- QR code et PNG sont faits par MistyFile (aucune nouvelle bibliothèque), et testés.
- À la déconnexion du compte Google, les images reçues de ce compte sont effacées (PC et Switch).

## [0.6.1] - 2026-12-08

### Fonctionnalités
- **Mode Google Drive sur la Switch** : connexion à Google par code (page « Compte Google »), puis **Synchroniser**, **Envoyer** et **Recevoir** entre la Switch et le Drive, sans le PC. Le PC et la Switch n'ont plus besoin d'être allumés en même temps, ni sur le même réseau.
- **Rien à configurer pour se connecter à Google** : les versions publiées contiennent l'identifiant Google de MistyFile, sur le PC comme sur la Switch.
- **Une liste de jeux par mode** : le mode Réseau local et le mode Google Drive ont chacun leur liste et leurs réglages de synchronisation (« Demander avant de remplacer », « Vérifier les jeux à l'ouverture »). Ajouter, modifier ou retirer un jeu dans un mode ne touche jamais l'autre. Liste du mode Google Drive : `drive_games.json` (PC : `%APPDATA%\MistyFile\`, Switch : `sdmc:/config/MistyFile/`).
- **Ajouter un jeu en mode Google Drive**, sur le PC et sur la Switch. Sur le PC, un jeu du mode Réseau local se copie en un clic (emplacement, dossier PC et nom), et garde son icône.
- Un jeu envoyé par un autre appareil apparaît « Seulement sur Google Drive » : **Ajouter à cette Switch**, ou choisir son dossier sur le PC.
- **Pare-feu Windows** : si la Switch n'est pas connectée, l'app PC vérifie le pare-feu et l'explique sur la page des jeux. Réseau en profil public : bouton **Ouvrir les paramètres réseau**. MistyFile bloqué sur le réseau privé : bouton **Autoriser sur les réseaux privés** (une règle limitée aux réseaux privés et aux appareils du réseau local, après l'accord d'un administrateur).

### Sécurité
- Switch : autorisation Google gardée sur la carte SD, chiffrée avec une clé liée à la console ; HTTPS avec les certificats, le nom et la date vérifiés par le service SSL de la console.
- Une liste de jeux illisible n'est jamais écrasée : elle est mise de côté (`drive_games.json.damaged`) et le Journal le signale.
- Switch : une restauration de copie de sécurité attend la fin d'une copie avec Google Drive (jamais deux accès en même temps aux sauvegardes).
- Le mode Google Drive n'ouvre aucun port : il marche sur n'importe quel réseau.

### Compilation
- La Switch lit aussi `google_client.txt` (Makefile, comme CMake pour le PC) : valeurs vérifiées, jamais affichées, fichier toujours ignoré par git.

### Documentation
- README : section « Réseau et ports » (aucun port à ouvrir sur la box, pare-feu du PC), mode Google Drive sur la Switch, listes séparées.
- Politique de confidentialité (`PRIVACY.md`, en français et en anglais), demandée par Google pour publier l'app : MistyFile ne collecte aucune donnée.

## [0.6.0] - 2026-12-08

### Fonctionnalités
- **Mode Google Drive sur le PC** : les sauvegardes du PC sont gardées dans un dossier « MistyFile » de votre Google Drive, un dossier par jeu. **Synchroniser**, **Envoyer** et **Recevoir** marchent comme en réseau local, avec les mêmes états et la même détection des conflits.
- Connexion à Google par code (page « Compte Google ») : MistyFile affiche un code à saisir sur `google.com/device` depuis un téléphone ou un ordinateur. Votre mot de passe n'entre jamais dans MistyFile.
- MistyFile ne voit que les fichiers qu'il a créés sur le Drive (autorisation `drive.file`).
- Les jeux trouvés sur le Drive (envoyés depuis un autre PC) apparaissent dans la liste : choisissez leur dossier PC pour les récupérer.
- Anciennes versions sur le Drive, selon le réglage « Copies de sécurité à garder ». « Supprimer de Google Drive » met un jeu dans la corbeille du Drive (récupérable pendant 30 jours).
- Envois reprenables : un gros fichier part par morceaux, et une coupure reprend là où l'envoi s'était arrêté.
- Switch : l'accueil indique que le mode Google Drive existe déjà sur le PC.

### Sécurité
- Autorisation Google gardée chiffrée par Windows (DPAPI), annulée auprès de Google à la déconnexion.
- HTTPS avec les certificats vérifiés par Windows (WinHTTP). Seules les adresses de Google sont contactées.
- Une sauvegarde reçue du Drive est vérifiée (SHA-256, taille, noms de fichiers, programmes refusés) avant de remplacer quoi que ce soit, comme en réseau local.
- Le fichier de l'identifiant Google Cloud (`google_client.txt`) est ignoré par git, et le script de release vérifie qu'il ne peut pas être publié.

### Documentation
- Nouveau guide [docs/GOOGLE_CLOUD.md](docs/GOOGLE_CLOUD.md) : créer l'identifiant Google Cloud pour compiler MistyFile avec le mode Google Drive.

## [0.5.1] - 2026-12-08

### Fonctionnalités
- Écran d'accueil au lancement, sur le PC et sur la Switch : choix entre **Google Drive** et **Réseau local**. Le curseur part de la dernière case choisie.
- Google Drive : page « Bientôt disponible » en attendant la synchronisation par le Drive.
- Entrée **Accueil** dans la liste de gauche pour changer de mode. Sur la Switch, **B** depuis la liste y revient aussi, et la connexion au PC est fermée. Une copie en cours demande confirmation, comme pour Quitter.
- La Switch ne se connecte au PC qu'en mode Réseau local. Sur le PC, le serveur pour la Switch reste actif même pendant l'accueil : une demande d'association ouvre le mode local.
- Copies de sécurité réglables **par jeu** (page du jeu, « Copies de sécurité à garder ») : aucune, 1, 3, 5, 10, 20 ou 50, ou « Par défaut » (le réglage général). Le nombre vaut sur le PC et sur la Switch. Quand il est atteint, la plus ancienne copie est remplacée.

### Corrections
- Switch : l'app plantait quand l'image des lettres affichées devait s'agrandir (par exemple après la page Google Drive puis « Ajouter un jeu »). La police était chargée avant le rendu, dans un autre format que celui des images suivantes.
- Switch : en cas de plantage, l'app note où dans `config/MistyFile/crash.txt` sur la carte SD, pour pouvoir corriger.
- Les textes trop longs ne sont plus coupés par « … » : ils passent à la ligne, et la ligne s'agrandit (liste des jeux, page d'un jeu, paramètres, cases de l'accueil). Dans la liste des jeux, « synchronisé le … » passe sous l'état s'il ne tient pas à côté.

## [0.5.0] - 2026-12-07

Première version publiée.

### Fonctionnalités
- Synchronisation des sauvegardes entre la Switch et le PC en réseau local, dans les deux sens, avec détection des conflits.
- Jeux officiels (par utilisateur) et homebrews (dossier de sauvegarde sur la carte SD, forwarder facultatif).
- Tout se pilote aussi depuis la Switch, y compris le choix du dossier sur le PC.
- Copies de sécurité automatiques sur le PC et sur la Switch, restauration depuis la Switch.
- Association par code à 6 chiffres (CPace), reconnexion automatique, liaison chiffrée (X25519, ChaCha20-Poly1305), réseau local uniquement.
- Icônes des jeux partagées entre le PC et la Switch.

### Nouveautés par rapport aux versions de développement
- Anglais et français. L'app est en anglais à la première installation, et la langue est commune aux deux apps.
- Mode hors ligne sur la Switch : liste des jeux et dernier état connu sans le PC.
- Textes de l'interface revus.
- Switch : les pages défilent en douceur, à la croix, au stick et au doigt (la page continue sur son élan quand on la lâche).

### Corrections
- Switch : un stick poussé en diagonale ne fait plus quitter la page en cours (une seule direction est prise en compte à la fois).
- Switch : **B** ferme les fenêtres de confirmation.

### Sécurité
- Association : après 3 codes incorrects, elle est bloquée 30 secondes, puis de plus en plus longtemps. Le code et ses essais sont les mêmes pour toutes les Switch : se reconnecter ne redonne pas d'essais.
- Le PC refuse une sauvegarde qui contient un programme, un script ou un raccourci (`.exe`, `.bat`, `.lnk`, `.ps1`…).
- Dossiers interdits vérifiés aussi à travers les jonctions et les noms courts (`PROGRA~1`). Dossiers Microsoft d'AppData, profils PowerShell et clés SSH ajoutés.
- Depuis la Switch, seuls les dossiers des disques du PC peuvent être choisis (pas de dossier réseau `\\serveur\partage`).
- Noms de fichiers que Windows détournerait (`CON`, `NUL.txt`, point ou espace final) refusés.

### Compatibilité
- Protocole réseau v4 : ne se connecte pas aux versions 0.4 et antérieures.

## 0.1 à 0.4 - versions de développement

Non publiées, sous les noms SaveBridge (0.1, 0.2) puis NimbusNX (0.3). Leurs réglages, associations et copies de sécurité sont repris automatiquement par MistyFile.
