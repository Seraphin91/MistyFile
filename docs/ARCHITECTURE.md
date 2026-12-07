# Architecture de MistyFile 0.6 : deux modes, local et Google Drive

Décisions prises le 8 décembre 2026, avant la refonte (branche `refonte`).

## Les deux modes

Au lancement, le PC et la Switch affichent toujours un **accueil** avec deux grandes cases :

| Case | Fonctionnement |
|---|---|
| **Google Drive** (sauvegarde à distance) | Chaque appareil se synchronise avec le Drive, seul. Le PC et la Switch n'ont jamais besoin d'être allumés en même temps. Plusieurs appareils peuvent partager le même Drive. |
| **Réseau local** | Le fonctionnement de la 0.5 : le PC et la Switch ouverts en même temps, sur le même réseau. |

- Sur la Switch, le curseur est sur la **dernière case choisie** : un appui sur A suffit.
- Pour revenir à l'accueil : l'entrée **Accueil** de la liste de gauche, ou **B** depuis cette liste.
- Le PC garde son service local actif quel que soit l'écran affiché : une Switch en mode local peut toujours s'y connecter. Si une Switch demande à s'associer, le PC passe tout seul en mode local pour afficher le code.

## Mode Google Drive

### Connexion
- Méthode « appareil » de Google (OAuth 2.0 pour appareils à saisie limitée), sur la Switch et sur le PC : l'app affiche un code et un QR code, l'utilisateur valide sur son téléphone ou son navigateur. Un seul identifiant d'app pour les deux.
- Droit demandé : `drive.file` uniquement. MistyFile ne voit que les fichiers qu'il a créés, jamais le reste du Drive.
- **On reste connecté** : le jeton de renouvellement est gardé (PC : protégé par Windows, DPAPI ; Switch : carte SD). Il n'est effacé que par **Se déconnecter**, dans la page Google Drive (qui remplace la page « Connexion au PC » de ce mode).
- Le projet Google Cloud doit être en production (en mode test, Google déconnecte au bout de 7 jours).

### Organisation sur le Drive
```
MistyFile/
  switch/
    games.json                      liste des jeux, partagée par tous les appareils
    homebrew/<nom du jeu>/
      save.zip                      save actuelle
      history/<date>.zip            versions précédentes
    official/<nom du jeu> (<title ID>)/<utilisateur> (<id court>)/
      save.zip
      history/<date>.zip
```
- **Un zip par save** : une seule requête par transfert, remplacement d'un coup, compression. Il s'ouvre aussi à la main en cas de besoin.
- Les noms de dossiers sont faits pour être lisibles. L'app se repère avec des identifiants rangés dans les propriétés cachées des fichiers (`appProperties`) : renommer un dossier dans le Drive ne casse rien.
- `save.zip` porte dans ses propriétés l'empreinte SHA-256 de la save, sa taille, son nombre de fichiers, sa date et l'appareil qui l'a envoyée. Une seule requête de liste donne l'état de tous les jeux.
- `games.json` : identifiant, nom, emplacement sur la Switch (title ID et utilisateur, ou dossier de la carte SD), nombre de copies de sécurité. Le dossier du PC n'y est pas : il est propre à chaque PC et reste sur le PC.

### Qui est le plus récent
Comme en mode local, sans comparer de dates (les horloges ne sont pas fiables). Chaque appareil compare :
- l'empreinte de sa save ;
- l'empreinte de `save.zip` sur le Drive ;
- l'empreinte de sa dernière synchro avec le Drive, gardée par l'appareil.

Résultat : à jour, plus récente ici (à envoyer), plus récente sur le Drive (à récupérer), ou conflit. Si deux appareils envoient en même temps, l'empreinte est relue juste avant de remplacer `save.zip` : un changement entre-temps devient un conflit au lieu d'écraser.

### Copies de sécurité
- Nombre choisi **par jeu** (le réglage général sert de valeur par défaut pour les nouveaux jeux).
- Avant chaque remplacement, l'ancienne save est gardée : sur l'appareil qui reçoit et, en mode Drive, dans `history/` sur le Drive.
- Quand le maximum est atteint, la **plus ancienne** copie est supprimée.

## Sécurité
- HTTPS partout, certificats vérifiés (Windows sur le PC ; liste des autorités de Google intégrée à l'app sur la Switch).
- Droit `drive.file` : un jeton volé ne donne accès qu'aux saves MistyFile.
- Contenu reçu du Drive vérifié comme en mode local : chemins des fichiers du zip, programmes et scripts refusés sur le PC, taille maximale, empreinte contrôlée après l'écriture.
- Les garde-fous des dossiers du PC restent les mêmes.

## Vitesse
- Une requête pour l'état de tous les jeux, une requête par envoi (envoi en plusieurs morceaux au-delà de 5 Mo, qui reprend après une coupure).
- Le zip est fait en flux pendant l'envoi : pas de copie complète en mémoire.
- Une save inchangée (même empreinte) n'est jamais renvoyée.
- Le réseau tourne dans un fil séparé : l'interface reste fluide.

## Technologies
| Besoin | PC | Switch |
|---|---|---|
| HTTPS | WinHTTP (inclus dans Windows) | libcurl + mbedTLS (paquets devkitPro) |
| Zip | miniz (MIT) | miniz |
| JSON | petit lecteur JSON intégré | le même |
| QR code | — | qrcodegen (MIT) |

## Organisation du code
- `core/` : tout ce qui est commun, y compris la logique de synchro (déplacée depuis `pc/`), le client Google Drive, la connexion, le zip.
- `ui/` : les écrans communs. Un « modèle Drive » branche le mode Drive sur les mêmes écrans (liste des jeux, page d'un jeu) que le mode local. Nouveaux écrans : accueil, connexion à Google.
- Seule la couche HTTPS diffère entre le PC et la Switch.

## Étapes
1. Accueil à deux cases ; copies de sécurité réglables par jeu ; logique de synchro déplacée dans `core/`. Le mode local doit marcher exactement comme en 0.5, tests à l'appui.
2. Mode Drive sur le PC.
3. Mode Drive sur la Switch.
4. Finitions : historique sur le Drive, conflits, messages sans connexion.
