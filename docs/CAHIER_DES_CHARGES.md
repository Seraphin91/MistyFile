# Cahier des charges — MistyFile *(nom provisoire)*

> Synchronisation des sauvegardes de jeux entre une Switch (CFW) et un PC, en réseau local.
> Version 0.1 — 6 décembre 2026 — brouillon à valider.

> **État en 0.5 (décembre 2026)** : le PC garde la configuration et fait les comparaisons ; la Switch affiche les mêmes écrans et pilote tout à distance. F1 à F8 sont en place dans leur forme de base. Restent notamment : agrandir une save officielle trop petite (F4), surveiller l'émulateur sur le PC (F7, prévu en v1.1), restaurer une copie depuis l'app PC (aujourd'hui, son dossier s'ouvre dans l'Explorateur). En plus de ce cahier : anglais / français, et liste des jeux consultable hors ligne sur la Switch. Le mode d'emploi et l'état des tests sont dans le [README](../README.md).

---

## 1. Contexte et objectif

Le même jeu se joue tantôt sur PC (émulateur ou portage, meilleure qualité), tantôt sur Switch en portable. Aujourd'hui, il faut transférer les sauvegardes à la main entre les deux, ce qui est long et risqué.

**Objectif :** deux petites applications, une sur PC et une sur Switch. Quand les deux sont ouvertes, elles se trouvent sur le réseau, affichent pour chaque jeu quel côté est à jour, et mettent tout à jour en un bouton.

Le logiciel doit pouvoir être donné à des amis : chacun a sa propre paire PC + Switch, sans compte ni serveur central.

### Pourquoi ne pas utiliser un outil existant

| Outil | Ce qu'il fait | Ce qui manque |
|---|---|---|
| NX Save Sync | Transfert Switch ↔ PC en réseau local | Manuel (IP à saisir, envoi un par un), écrase le dossier PC sans backup, pas de statut « qui est à jour » |
| uNSS | Push/pull vers un serveur Python à héberger | Serveur à faire tourner, rien côté émulateur PC |
| JKSV | Gestionnaire de saves, backup Google Drive / WebDAV | Ne range pas les saves dans les dossiers PC, pas de synchro |

Aucun ne combine : association jeu ↔ dossier PC, saves officielles **et** homebrew, détection automatique du côté le plus récent, gestion des conflits et historique.

---

## 2. Principes directeurs

1. **Ne jamais perdre une sauvegarde.** Toute écriture est précédée d'un backup. En cas de doute, l'app demande au lieu de deviner.
2. **Rien ne tourne en permanence.** On ouvre les deux apps le temps de synchroniser. Une fois fermées : aucun processus, aucun port réseau ouvert.
3. **Deux apps symétriques.** Même liste de jeux, mêmes statuts, mêmes boutons sur PC et sur Switch. On peut tout piloter depuis l'un ou l'autre.
4. **Chaque côté configure ce qu'il connaît.** L'emplacement de la save Switch se choisit sur la Switch, le dossier PC se choisit sur le PC (sélecteur de dossier Windows).
5. **Réseau local uniquement (v1).** Wi-Fi / Ethernet de la maison, pas d'Internet.

---

## 3. Périmètre

### Inclus dans la v1
- Jeux officiels : saves stockées dans la mémoire interne de la Switch (identifiées par title ID + profil utilisateur).
- Jeux homebrew : dossier de saves sur la carte SD (ex. `sdmc:/switch/<jeu>/saves`).
- PC sous Windows.
- Appairage d'**une** Switch avec **un** PC.

### Hors v1 (prévu plus tard)
- Linux / Steam Deck / macOS (l'architecture le permet, mais pas testé en v1).
- Synchro hors réseau local (à distance).
- Synchro automatique en arrière-plan (module système Switch).
- Détection automatique des dossiers de saves des émulateurs connus.
- Synchro Switch ↔ Switch, plusieurs PC.

---

## 4. Utilisation type

1. J'ai joué à Xenoblade sur PC. J'ouvre l'app PC et l'app Switch.
2. Elles se connectent toutes seules. Xenoblade affiche **« PC plus récent »** sur les deux écrans.
3. J'appuie sur **« Tout mettre à jour »** (sur le PC ou sur la Switch, au choix). La save PC est copiée sur la Switch, l'ancienne save Switch étant d'abord archivée.
4. Je ferme les deux apps et je joue en portable.
5. De retour au PC, même chose dans l'autre sens : Xenoblade affiche **« Switch plus récente »**.

---

## 5. Fonctionnalités

### F1 — Connexion et appairage
- À son ouverture, l'app PC attend une connexion sur le réseau local. L'app Switch la trouve automatiquement (diffusion sur le réseau). Saisie manuelle de l'IP du PC en secours.
- **Premier contact :** le PC affiche un code à 6 chiffres, à taper sur la Switch (clavier système). Les deux apps mémorisent ensuite une clé partagée : plus de code aux connexions suivantes.
- Chaque app n'accepte que l'appareil avec lequel elle est appairée. Bouton « Oublier l'appareil » pour en changer.
- Indicateur de connexion toujours visible : « Connecté à <nom> », « En attente de l'autre appareil… ».
- Si la connexion est perdue (Switch en veille, Wi-Fi coupé), les deux apps le détectent en quelques secondes et repassent en attente.

### F2 — Écran principal : la liste des jeux (identique des deux côtés)
Pour chaque jeu : icône, nom, type (Officiel / Homebrew), statut, date de dernière modification de chaque côté, date de dernière synchro.

| Statut | Signification | Action de « Tout mettre à jour » |
|---|---|---|
| ✔ À jour | Les deux saves sont identiques | Rien |
| ← PC plus récent | Seul le PC a changé depuis la dernière synchro | Copie PC → Switch |
| → Switch plus récente | Seule la Switch a changé depuis la dernière synchro | Copie Switch → PC |
| ⚠ Conflit | Les deux ont changé depuis la dernière synchro | Rien — choix manuel |
| ★ Première synchro | Jamais synchronisé et les deux saves diffèrent | Rien — choix manuel |
| ⚙ À configurer | L'emplacement n'est pas défini d'un des deux côtés | Rien |
| ✖ Introuvable | Dossier ou save absent | Rien |

- **Bouton principal « Tout mettre à jour »** : applique toutes les copies sans ambiguïté. Les conflits et premières synchros sont listés à part, pour que l'utilisateur choisisse.
- **Par jeu :** « Mettre à jour », « Garder la version PC », « Garder la version Switch », « Historique ».
- **App ouverte seule :** la liste reste consultable. Pour son propre côté, l'app indique si la save a été **modifiée depuis la dernière synchro** (rappel « pense à synchroniser »), mais ne peut rien dire de l'autre côté.

### F3 — Ajouter / retirer un jeu
- **Sur la Switch :**
  - *Officiel* : liste des jeux installés qui ont une save pour le profil choisi (nom et icône lus sur la console).
  - *Homebrew* : explorateur de la carte SD pour choisir le dossier de saves, et un nom libre.
- **Sur le PC :** bouton « Ajouter un jeu » → sélecteur de dossier Windows + nom, ou « Associer » à un jeu déjà déclaré sur la Switch.
- **Fusion des listes :** dès que les deux apps sont connectées, un jeu ajouté d'un côté apparaît de l'autre en « ⚙ À configurer » avec un bouton pour choisir son emplacement. Les icônes des jeux officiels sont envoyées par la Switch au PC.
- Un jeu officiel est reconnu par son title ID ; un homebrew par l'identifiant créé lors de l'ajout.
- **Retirer un jeu** arrête seulement le suivi : aucun fichier n'est jamais supprimé.

### F4 — Transfert d'une save
- Une save = un dossier entier (fichiers et sous-dossiers), envoyé en une seule archive.
- Côté destination, dans cet ordre :
  1. archiver la version actuelle (F6) ;
  2. écrire la nouvelle version dans un emplacement temporaire ;
  3. remplacer l'ancienne ;
  4. vérifier l'empreinte du résultat ;
  5. en cas d'échec à n'importe quelle étape : restaurer automatiquement la version archivée.
- **Save officielle Switch :** écriture dans la save de la console puis validation (commit). Si la nouvelle save est plus grande que l'espace réservé au jeu, l'agrandir (comme le fait JKSV). Si c'est impossible : échec propre, l'ancienne save reste intacte.
- Barre de progression affichée sur les deux apps.

### F5 — Savoir quel côté est à jour
Les horloges du PC et de la Switch ne sont pas fiables l'une par rapport à l'autre : **on ne compare jamais les dates**.

- Chaque app calcule l'**empreinte** de sa save : SHA-256 calculé sur la liste triée des fichiers (chemin relatif normalisé avec `/` + contenu).
- À chaque synchro réussie, les deux apps mémorisent l'empreinte commune : c'est la **référence**.
- Comparaison (S = empreinte Switch, P = empreinte PC, R = référence) :

| Situation | Statut |
|---|---|
| S = P | ✔ À jour (la référence est mise à jour si besoin) |
| S = R et P ≠ R | ← PC plus récent |
| P = R et S ≠ R | → Switch plus récente |
| S ≠ R et P ≠ R et S ≠ P | ⚠ Conflit |
| Pas de référence et S ≠ P | ★ Première synchro |
| Références différentes entre PC et Switch (synchro interrompue) | ★ Première synchro (on redemande) |

- Les dates de modification servent uniquement à l'affichage, pour aider à choisir en cas de conflit.

### F6 — Backups et historique
- Avant tout écrasement, la version remplacée est archivée localement, horodatée, avec son origine.
- Conservation par jeu : 10 versions sur PC, 5 sur Switch (réglable). Les saves font en général quelques Mo.
- Au premier ajout d'un jeu, sa save actuelle est archivée des deux côtés.
- Écran **Historique** : liste des versions (date, origine, taille) → « Restaurer ». Une restauration archive elle aussi la version qu'elle remplace.

### F7 — Garde-fous
- **Switch :** refuser d'écrire la save d'un jeu officiel s'il est en cours d'exécution, même suspendu sur le menu HOME → message « Ferme complètement le jeu ».
- **PC (v1.1) :** par jeu, un nom de processus à surveiller (ex. l'exécutable de l'émulateur). S'il tourne, avertir avant d'écrire.
- Confirmation avant tout choix manuel (« Garder la version PC » etc.), avec rappel de ce qui va être remplacé.
- Journal des opérations sur chaque appareil (fichier texte).

### F8 — Profils utilisateur Switch
- Au lancement, l'app affiche sa propre liste des profils de la console (le sélecteur système n'est pas disponible quand le homebrew est lancé depuis l'Album). Le dernier profil utilisé est mémorisé.
- Chaque jeu officiel suivi est lié à un profil.

---

## 6. Exigences non fonctionnelles

| Domaine | Exigence |
|---|---|
| Légèreté | Aucun processus en arrière-plan. Les apps ne tournent que lorsqu'elles sont ouvertes. Démarrage en moins de 2 s. |
| Fiabilité | Aucune écriture sans backup préalable. Transfert « tout ou rien » : une coupure ne laisse jamais une save à moitié écrite. |
| Sécurité | L'app PC n'écoute que lorsqu'elle est ouverte, et seulement sur le réseau local. Elle n'accepte que l'appareil appairé et n'écrit que dans les dossiers déclarés pour un jeu. Le transport n'est pas chiffré en v1 (saves non sensibles), mais chaque échange est authentifié avec la clé d'appairage. |
| Distribution | Une archive contenant `MistyFile.exe`, `MistyFile.nro` et un guide. Aucun runtime à installer. |
| Portabilité | Code PC écrit pour pouvoir être compilé sous Linux plus tard. |
| Langue | Français (anglais plus tard). |
| Ergonomie Switch | Utilisable entièrement à la manette, et au tactile en portable. |

---

## 7. Architecture technique

```
┌──────────── App Switch (.nro) ────────────┐          ┌────────────── App PC (.exe) ──────────────┐
│  Interface (écrans communs)               │          │  Interface (écrans communs)               │
│  core : statuts, empreintes, archives     │  TCP     │  core : statuts, empreintes, archives     │
│  Accès saves : NAND (libnx) + carte SD    │◄────────►│  Accès dossiers PC + sélecteur Windows    │
│  Réseau : client                          │  local   │  Réseau : serveur (seulement si ouverte)  │
└───────────────────────────────────────────┘          └───────────────────────────────────────────┘
```

### Choix techniques
- **Langage : C++17 des deux côtés.** La logique de synchro (statuts, empreintes, protocole, archives) est écrite **une seule fois** dans `core/` et compilée pour PC et Switch : les deux apps calculent exactement la même chose.
- **Interface : Dear ImGui sur les deux** (SDL2 + OpenGL). Les écrans sont du code commun : la symétrie PC / Switch est garantie. Côté Switch : police agrandie, navigation manette et tactile activées.
- **Réseau : une connexion TCP persistante**, ouverte par la Switch vers le PC, sur laquelle les deux côtés peuvent envoyer des messages (messages JSON pour les commandes, données binaires pour les saves). Ça permet de déclencher une action depuis n'importe quelle app.
  - Découverte : la Switch diffuse un message UDP sur le réseau local, l'app PC répond avec son nom et son port.
  - Battement de cœur toutes les 2 s pour détecter une déconnexion.
  - Ports : à fixer (ex. 47820 TCP / 47821 UDP).
- **Bibliothèques envisagées :**
  - commun : nlohmann/json (JSON), miniz (archives zip), picosha2 (SHA-256), Dear ImGui, SDL2 ;
  - Switch : devkitPro (devkitA64 + libnx), switch-sdl2, switch-mesa (OpenGL) ;
  - PC : nativefiledialog-extended (sélecteur de dossier), Winsock.
- **Compilation :** CMake pour le PC (CLion + MinGW, déjà installés) ; Makefile devkitPro pour la Switch.

### Choix écartés
- **Agent PC toujours allumé** : écarté. Il obligeait à faire tourner un processus en permanence et à le lancer au démarrage de Windows.
- **Partage de dossier Windows (SMB)** : écarté. Configuration pénible, il faut le mot de passe de la session Windows, et ce n'est pas adapté pour des amis.
- **C# / Avalonia côté PC** : écarté pour la v1. La logique de synchro serait écrite deux fois, dans deux langages, avec le risque que les deux apps ne calculent pas la même chose.
- **Borealis côté Switch** (look natif Switch) : possible plus tard, mais il faudrait alors écrire deux interfaces différentes.

### Arborescence du projet
```
Switch_Claude/
├─ core/          logique commune : modèle, statuts, empreintes, archives, protocole
├─ ui/            écrans Dear ImGui communs
├─ pc/            point d'entrée PC, accès dossiers, serveur réseau, sélecteur de dossier
├─ switch/        point d'entrée Switch, accès saves NAND/SD, profils, client réseau
├─ third_party/   bibliothèques externes
└─ docs/          ce cahier des charges, guide d'installation
```

### Stockage des données
| | PC | Switch |
|---|---|---|
| Application | n'importe où (exe autonome) | `sdmc:/switch/MistyFile.nro` |
| Configuration | `%APPDATA%\MistyFile\config.json` | `sdmc:/config/MistyFile/config.json` |
| Backups | `%APPDATA%\MistyFile\backups\<jeu>\<date>.zip` | `sdmc:/config/MistyFile/backups/<jeu>/<date>.zip` |
| Journal | `%APPDATA%\MistyFile\logs\` | `sdmc:/config/MistyFile/logs/` |

### Modèle de données (exemple de `config.json` côté PC)
```json
{
  "device": { "id": "c1f0…", "name": "PC salon" },
  "pairing": { "peerId": "9a7e…", "peerName": "Switch", "key": "…" },
  "games": [
    {
      "id": "official-0100XXXXXXXXXXXX",
      "name": "Xenoblade Chronicles DE",
      "type": "official",
      "titleId": "0100XXXXXXXXXXXX",
      "location": "D:/Emu/saves/xenoblade",
      "lastSync": { "hash": "sha256:…", "date": "2026-12-06T21:14:00", "direction": "switch->pc" }
    },
    {
      "id": "hb-5d2c…",
      "name": "Port Y",
      "type": "homebrew",
      "location": null,
      "lastSync": null
    }
  ]
}
```
- `id`, `name`, `type` et `titleId` sont **partagés** entre les deux apps.
- `location` est **propre à chaque appareil** : dossier PC d'un côté ; profil + title ID ou chemin SD de l'autre.
- `lastSync.hash` est la référence de F5, mémorisée des deux côtés.

---

## 8. Risques et points d'attention

| Risque | Impact | Parade |
|---|---|---|
| Écriture d'une save officielle qui échoue en cours | Save Switch corrompue | Backup préalable, commit à la fin seulement, vérification de l'empreinte, restauration automatique |
| Save PC plus grande que l'espace réservé sur Switch | Écriture impossible | Agrandissement de la save ; sinon refus sans rien toucher |
| Jeu ouvert pendant la synchro | Le jeu réécrit par-dessus, ou save corrompue | Détection du jeu en cours sur Switch, refus ; surveillance du processus sur PC (v1.1) |
| Format de save différent entre PC et Switch (portage natif) | Save illisible d'un côté | Tester une fois à la main par jeu avant de l'ajouter. Les backups permettent de revenir en arrière |
| Pare-feu Windows / réseau en profil « Public » | Les apps ne se voient pas | Au premier lancement, autoriser l'app sur les réseaux privés ; message d'aide si la Switch ne trouve pas le PC |
| Wi-Fi qui isole les appareils (réseau invité, certaines box) | Connexion impossible | Indiqué dans le guide : utiliser le réseau principal |
| Homebrew lancé depuis l'Album (mode applet) | Mémoire réduite, sélecteur de profil système indisponible | Liste de profils maison ; si besoin, lancer en maintenant R sur un jeu |
| Mise à jour du firmware / d'Atmosphère | Le homebrew peut cesser de fonctionner | Garder libnx à jour, recompiler |

---

## 9. Jalons

| Jalon | Contenu | But |
|---|---|---|
| **J0 — Preuves de concept** | (a) App Switch en mode texte qui liste les jeux installés et copie la save de Xenoblade sur la SD, puis la réécrit. (b) Connexion TCP PC ↔ Switch et envoi d'un fichier. | Lever les deux risques techniques principaux avant d'écrire l'interface |
| **J1 — MVP** | F1, F2, F3, F4, F5 + backups simples (F6) | Usage perso au quotidien |
| **J2 — Robustesse** | Historique et restauration, garde-fous (F7), agrandissement des saves, profils (F8) complets | Confiance totale dans l'outil |
| **J3 — Version pour les amis** | Archive de distribution, guide d'installation, test sur une autre console et un autre PC | Diffusion |
| **Plus tard** | Linux / Steam Deck, détection des dossiers d'émulateurs, synchro à distance, module en arrière-plan | — |

---

## 10. Critères d'acceptation de la v1

- [ ] Aller-retour PC → Switch → PC sur Xenoblade : la save est identique (même empreinte) et le jeu la charge des deux côtés.
- [ ] Même aller-retour sur un jeu homebrew avec saves sur la SD.
- [ ] Wi-Fi coupé en plein transfert : l'ancienne save est intacte des deux côtés.
- [ ] Conflit simulé (jouer des deux côtés sans synchroniser) : l'app demande, aucune copie automatique.
- [ ] Les deux apps fermées : plus aucun processus MistyFile dans le gestionnaire des tâches.
- [ ] « Tout mettre à jour » lancé depuis le PC **et** depuis la Switch donne le même résultat.
- [ ] Un ami installe et appaire ses deux appareils en moins de 10 minutes avec le guide.

---

## 11. Questions ouvertes

1. **Nom définitif** de l'application.
2. **Xenoblade :** émulateur ou portage natif ? Utile pour les tests uniquement : le dossier PC se choisit à la main dans tous les cas.
3. **Nombre de backups** conservés par défaut (10 PC / 5 Switch proposés).
4. **Linux / Steam Deck** pour les amis : à prévoir dès J3 ou plus tard ?
5. **Interface Switch :** Dear ImGui partagé avec le PC (proposé) ou Borealis (look natif, mais deux interfaces à écrire) ?
