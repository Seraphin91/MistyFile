# Journal des versions

Les numéros suivent le [versionnage sémantique](https://semver.org/lang/fr/). Le PC et la Switch doivent toujours avoir la même version.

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
