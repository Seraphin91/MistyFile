# Google Drive : créer l'identifiant Google Cloud

> [!NOTE]
> Ce guide est pour la personne qui **compile et publie** MistyFile. Pour utiliser une version publiée (page Releases), il n'y a rien à faire : l'identifiant est déjà dans `MistyFile.exe` et `MistyFile.nro`, il suffit de se connecter à Google depuis l'app.

Pour utiliser Google Drive, MistyFile a besoin d'un **identifiant client** Google Cloud : un nom (`client_id`) et un code secret (`client_secret`) que Google donne à une application. C'est gratuit, sans carte bancaire, et à faire **une seule fois** (une quinzaine de minutes). Le même identifiant sert au PC et à la Switch.

Sans cet identifiant, MistyFile se compile et fonctionne quand même en réseau local. La page « Compte Google » du mode Google Drive explique alors qu'il manque.

La console Google peut s'afficher en français ou en anglais : ce guide donne les deux noms, par exemple « Accès aux données » (*Data Access*).

## À savoir avant de commencer

- **MistyFile ne voit que ses propres fichiers.** Il demande une seule autorisation, `drive.file` : il peut lire uniquement les fichiers qu'il a créés lui-même (le dossier « MistyFile » de votre Drive). Le reste de votre Drive lui reste invisible.
- **Votre mot de passe Google n'entre jamais dans MistyFile.** La connexion se fait par code, comme sur une télévision : MistyFile affiche un code, que vous saisissez sur la page de Google depuis un téléphone ou un ordinateur.
- **Le code secret est compilé dans `MistyFile.exe` et `MistyFile.nro`.** Pour une application installée sur un appareil, Google sait qu'il ne peut pas rester vraiment secret : n'importe qui pourrait le lire dans le fichier. Il ne donne accès à aucun Drive, car chaque personne doit se connecter et autoriser MistyFile elle-même.
- **Ne le publiez pas pour autant.** Une autre personne pourrait l'utiliser au nom de votre projet et épuiser ses quotas. Le fichier `google_client.txt` est dans `.gitignore`, donc git ne l'envoie jamais sur GitHub. Ne collez jamais son contenu dans une discussion, une issue GitHub ou une capture d'écran.

## Étape 1 : choisir le compte Google du projet

Le projet Google Cloud appartient à un compte Google. L'adresse e-mail de ce compte apparaît sur la page d'autorisation de Google, quand quelqu'un se connecte à MistyFile.

Si vous ne voulez pas y montrer votre adresse personnelle, créez un compte Google réservé au projet (par exemple une nouvelle adresse Gmail).

Ce compte sert seulement à gérer le projet. Les sauvegardes, elles, vont sur le Drive du compte avec lequel vous vous connectez dans MistyFile, qui peut être un autre compte.

## Étape 2 : créer le projet

1. Ouvrez <https://console.cloud.google.com/> et connectez-vous avec le compte de l'étape 1.
2. Si c'est la première fois, acceptez les conditions d'utilisation.
3. En haut de la page, cliquez sur le sélecteur de projet, puis sur « Nouveau projet » (*New project*).
4. Nom du projet : `MistyFile`. Organisation : laissez « Aucune organisation ». Cliquez sur « Créer ».
5. Vérifiez que le projet **MistyFile** est bien sélectionné en haut de la page avant de continuer.

## Étape 3 : activer l'API Google Drive

1. Menu ☰ → « API et services » (*APIs & Services*) → « Bibliothèque » (*Library*).
2. Cherchez **Google Drive API**, ouvrez-la, puis cliquez sur « Activer » (*Enable*).

Sans cette étape, MistyFile affiche « L'API Google Drive n'est pas activée dans le projet Google Cloud ».

## Étape 4 : configurer la page d'autorisation

1. Menu ☰ → « API et services » → « Écran de consentement OAuth » (*OAuth consent screen*). La page s'appelle aussi **Google Auth Platform**.
2. Cliquez sur « Commencer » (*Get started*).
3. **Informations sur l'application** (*App information*) : nom `MistyFile`, et comme adresse d'assistance l'adresse du compte de l'étape 1. Cliquez sur « Suivant ».
4. **Cible** (*Audience*) : choisissez **Externe** (*External*). « Interne » est réservé aux entreprises qui ont Google Workspace. Cliquez sur « Suivant ».
5. **Coordonnées** (*Contact information*) : la même adresse. Cliquez sur « Suivant ».
6. Acceptez le règlement de Google sur les données des utilisateurs, puis cliquez sur « Créer ».

**N'ajoutez pas de logo** dans « Branding ». Avec un logo, Google doit valider l'application à la main, ce qui prend des jours ou des semaines.

## Étape 5 : demander l'accès à Google Drive

1. Dans Google Auth Platform, ouvrez « Accès aux données » (*Data Access*).
2. Cliquez sur « Ajouter ou supprimer des champs d'application » (*Add or remove scopes*).
3. Dans le filtre, tapez `drive.file`, puis cochez la ligne `.../auth/drive.file`. C'est l'accès aux seuls fichiers créés par l'application.
4. Cliquez sur « Mettre à jour » (*Update*), puis sur « Enregistrer » (*Save*) en bas de la page.

N'ajoutez aucune autre autorisation. `drive.file` fait partie des autorisations « non sensibles » : Google ne demande pas de validation pour elle.

## Étape 6 : créer l'identifiant client

1. Dans Google Auth Platform, ouvrez « Clients », puis cliquez sur « Créer un client » (*Create client*).
2. Type d'application : **Téléviseurs et périphériques à entrée limitée** (*TVs and Limited Input devices*). Ne choisissez pas « Application de bureau » : MistyFile se connecte par code, comme une télévision.
3. Nom : `MistyFile`. Cliquez sur « Créer ».
4. Une fenêtre affiche l'**ID client** et le **code secret du client**. **Copiez le code secret tout de suite** : Google ne l'affiche qu'une seule fois.

Si vous avez perdu le code secret, ouvrez le client dans « Clients », ajoutez un nouveau code secret, puis supprimez l'ancien.

## Étape 7 : publier l'application

1. Dans Google Auth Platform, ouvrez « Audience ».
2. Sous « État de publication » (*Publishing status*), il est écrit « En test » (*Testing*). Cliquez sur « Publier l'application » (*Publish app*), puis confirmez.
3. L'état devient « En production » (*In production*).

Cette étape est indispensable. Tant que l'application est « En test » :
- seules les adresses ajoutées comme testeurs peuvent se connecter ;
- Google retire l'accès au bout de **7 jours**, et MistyFile demande de se reconnecter chaque semaine.

Avec seulement `drive.file` et sans logo, la publication ne demande aucune validation de la part de Google.

## Étape 8 : donner l'identifiant à MistyFile

1. Dans le dossier du projet (celui qui contient `CMakeLists.txt`), créez un fichier texte nommé **`google_client.txt`**, par exemple avec le Bloc-notes.
2. Écrivez-y deux lignes, en remplaçant par vos valeurs de l'étape 6 :

   ```
   client_id=VOTRE_ID_CLIENT.apps.googleusercontent.com
   client_secret=VOTRE_CODE_SECRET
   ```

3. Vérifiez que git ignore bien ce fichier :

   ```
   git check-ignore -v google_client.txt
   ```

   La réponse doit citer la ligne `google_client.txt` du fichier `.gitignore`. Le fichier ne doit jamais apparaître dans `git status`.
4. Dans CLion, rechargez CMake : menu « File » → « Reload CMake Project ». La fenêtre CMake doit afficher `Google Drive: Google Cloud client found`.
5. Recompilez MistyFile.

Si une valeur est mal recopiée, CMake s'arrête avec `google_client.txt: invalid client_id` ou `google_client.txt: invalid client_secret`. Vérifiez qu'il n'y a ni guillemets ni texte en trop.

L'app Switch lit le même fichier : lancez `make` dans le dossier `switch` (terminal devkitPro). La compilation affiche `Google Drive: Google Cloud client found`, ou s'arrête sur les mêmes messages d'erreur. Le Makefile vérifie les valeurs et ne les affiche jamais. Après avoir modifié `google_client.txt`, relancez simplement `make` : seul ce qu'il faut est recompilé.

## Étape 9 : se connecter dans MistyFile

1. Ouvrez MistyFile et choisissez **Google Drive** sur l'écran d'accueil.
2. Ouvrez « Compte Google », puis cliquez sur « Se connecter à Google ».
3. Sur un téléphone ou un ordinateur, ouvrez la page indiquée (`google.com/device`), saisissez le code affiché par MistyFile, choisissez votre compte et autorisez MistyFile. Laissez la case Google Drive cochée.
4. La page de MistyFile se met à jour toute seule et affiche « Connecté en tant que » suivi de votre adresse.

L'autorisation est gardée dans `%APPDATA%\MistyFile\google.ini`, chiffrée par Windows (DPAPI) : elle n'est lisible que par votre session Windows, sur ce PC.

## Ce que MistyFile range sur votre Drive

```
MistyFile/
  Nom du jeu/
    Nom du jeu.zip                         sauvegarde actuelle
    Nom du jeu (2026-12-08 14.30).zip      ancienne version (copie de sécurité)
```

- Le nombre d'anciennes versions suit le réglage « Copies de sécurité à garder ». Les plus anciennes sont supprimées.
- Si vous renommez ou déplacez un dossier ou un fichier, MistyFile le retrouve quand même : il les reconnaît par une étiquette invisible, pas par leur nom ni par leur place. Au prochain envoi, il redonne au dossier le nom du jeu.
- Ne modifiez pas les fichiers `.zip` à la main. Un fichier que vous ajoutez vous-même sur le Drive est invisible pour MistyFile, puisqu'il ne l'a pas créé.
- « Supprimer de Google Drive » met le jeu dans la corbeille du Drive. Vous pouvez l'en sortir pendant 30 jours.

## Retirer l'accès à MistyFile

- Dans MistyFile : « Compte Google » → « Se déconnecter ». MistyFile demande à Google d'annuler l'autorisation et efface l'autorisation gardée (`google.ini` sur le PC, `google_account.txt` sur la Switch). Vos sauvegardes restent sur le Drive, sur le PC et sur la Switch.
- Ou depuis votre compte Google : <https://myaccount.google.com/connections>, puis MistyFile → supprimer l'accès.

## Dépannage

| Message dans MistyFile | Que faire |
|---|---|
| Cette copie de MistyFile n'a pas d'identifiant Google Cloud | Étape 8, puis recompilez. |
| Identifiant Google Cloud invalide | L'ID ou le code secret est mal recopié, ou le client n'est pas du type « Téléviseurs et périphériques à entrée limitée » (étape 6). Corrigez `google_client.txt`, rechargez CMake et recompilez. |
| L'API Google Drive n'est pas activée dans le projet Google Cloud | Étape 3. Après l'activation, attendez quelques minutes. |
| Accès Google expiré ou retiré : reconnectez-vous (chaque semaine) | L'application est restée « En test » : étape 7, puis reconnectez-vous. |
| Connexion refusée sur la page de Google | Vous avez cliqué sur « Annuler » sur la page de Google, ou l'application est encore « En test » (étape 7). |
| L'accès à Google Drive n'a pas été autorisé | Sur la page de Google, la case Google Drive était décochée. Reconnectez-vous et laissez-la cochée. |
| Le code a expiré : recommencez | Le code est valable environ 30 minutes. Cliquez à nouveau sur « Se connecter à Google ». |
| Connexion sécurisée refusée : le certificat de Google n'a pas pu être vérifié | Vérifiez la date et l'heure du PC ou de la console. Sur le PC, un antivirus qui inspecte les connexions HTTPS peut aussi en être la cause. |
| Pas de connexion Internet | Vérifiez la connexion du PC ou de la Switch. Sur le PC, un pare-feu peut bloquer MistyFile. |
| Votre Google Drive est plein | Libérez de l'espace sur le compte Google (Drive, Gmail et Photos partagent le même espace). |
