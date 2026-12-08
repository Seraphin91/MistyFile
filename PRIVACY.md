# Politique de confidentialité de MistyFile

*Dernière mise à jour : 8 décembre 2026* — [English version below](#privacy-policy-english)

MistyFile est une application gratuite et open source qui synchronise les sauvegardes de jeux entre une Nintendo Switch et un PC Windows. Elle fonctionne entièrement sur vos appareils : **l'éditeur de MistyFile n'a aucun serveur et ne reçoit, ne collecte et ne stocke aucune de vos données.**

## Mode réseau local

Les sauvegardes passent directement entre votre PC et votre Switch, chiffrées, sur votre réseau local. Rien ne sort de votre réseau.

## Mode Google Drive (facultatif)

MistyFile ne se connecte à un compte Google que si vous le choisissez.

- **Autorisation demandée** : `drive.file` uniquement. MistyFile n'a accès qu'aux fichiers et dossiers qu'il a lui-même créés. Il ne voit aucun autre fichier de votre Drive.
- **Ce que MistyFile fait sur votre Drive** : il crée un dossier « MistyFile », y envoie vos sauvegardes (fichiers zip), la liste de vos jeux et leurs images (fichiers PNG), les relit pour les recevoir sur vos appareils, et met à la corbeille les anciennes copies au-delà du nombre que vous avez choisi ou les jeux que vous retirez. Ce nombre est enregistré sur le dossier « MistyFile » (et sur le dossier d'un jeu), pour être le même sur tous vos appareils.
- **Adresse e-mail** : MistyFile lit l'adresse de votre compte Google pour afficher « Connecté en tant que … ». Elle reste sur votre appareil.
- **Autorisation de connexion** : elle est gardée chiffrée sur votre appareil uniquement (par Windows sur le PC, avec une clé liée à la console sur la Switch).
- Les échanges avec Google se font en HTTPS, directement entre votre appareil et Google.

L'utilisation par MistyFile des informations reçues des API Google respecte le [règlement sur les données utilisateur des services d'API Google](https://developers.google.com/terms/api-services-user-data-policy), y compris les exigences d'utilisation limitée (*Limited Use*). Ces données servent uniquement à synchroniser vos sauvegardes : elles ne sont jamais transmises à l'éditeur ni à des tiers, ni utilisées pour de la publicité ou pour entraîner des modèles d'IA.

## Ce que MistyFile ne fait pas

Pas de compte MistyFile, pas de statistiques d'utilisation, pas de publicité, pas de traceur. Le journal de l'application reste sur votre appareil.

## Supprimer vos données

- **Retirer l'accès au Drive** : « Se déconnecter » dans MistyFile (l'autorisation est aussi révoquée chez Google), ou dans votre compte Google : [Applications tierces](https://myaccount.google.com/connections).
- **Sur le Drive** : supprimez le dossier « MistyFile ».
- **Sur le PC** : supprimez le dossier `%APPDATA%\MistyFile`.
- **Sur la Switch** : supprimez le dossier `sdmc:/config/MistyFile`.

## Services tiers

Le mode Google Drive utilise les services de Google, soumis aux [règles de confidentialité de Google](https://policies.google.com/privacy).

## Modifications et contact

Toute modification de cette politique est publiée dans ce fichier, avec son historique sur GitHub. Pour toute question : [ouvrez une issue](https://github.com/Seraphin91/MistyFile/issues).

---

# Privacy policy (English)

*Last updated: December 8, 2026*

MistyFile is a free, open-source app that syncs game save data between a Nintendo Switch and a Windows PC. It runs entirely on your devices: **the MistyFile publisher has no servers and does not receive, collect or store any of your data.**

## Local network mode

Save data travels directly between your PC and your Switch, encrypted, over your local network. Nothing leaves your network.

## Google Drive mode (optional)

MistyFile connects to a Google account only if you choose to.

- **Permission requested**: `drive.file` only. MistyFile can access only the files and folders it created itself. It cannot see any other file in your Drive.
- **What MistyFile does in your Drive**: it creates a "MistyFile" folder, uploads your save data (zip files), your game list and their images (PNG files) there, reads them back to deliver them to your devices, and moves to the trash older copies beyond the number you chose, or games you remove. That number is stored on the "MistyFile" folder (and on a game's folder), so it is the same on all your devices.
- **Email address**: MistyFile reads your Google account's address to show "Signed in as …". It stays on your device.
- **Sign-in authorization**: it is stored encrypted on your device only (by Windows on the PC, with a key tied to the console on the Switch).
- All exchanges with Google use HTTPS, directly between your device and Google.

MistyFile's use and transfer of information received from Google APIs adheres to the [Google API Services User Data Policy](https://developers.google.com/terms/api-services-user-data-policy), including the Limited Use requirements. This data is used only to sync your save data: it is never sent to the publisher or to third parties, nor used for advertising or to train AI models.

## What MistyFile does not do

No MistyFile account, no usage statistics, no ads, no trackers. The app's log stays on your device.

## Deleting your data

- **Remove Drive access**: "Sign out" in MistyFile (the authorization is also revoked at Google), or in your Google account: [Third-party apps](https://myaccount.google.com/connections).
- **In your Drive**: delete the "MistyFile" folder.
- **On the PC**: delete the `%APPDATA%\MistyFile` folder.
- **On the Switch**: delete the `sdmc:/config/MistyFile` folder.

## Third-party services

Google Drive mode uses Google services, subject to the [Google Privacy Policy](https://policies.google.com/privacy).

## Changes and contact

Any change to this policy is published in this file, with its history on GitHub. For any question: [open an issue](https://github.com/Seraphin91/MistyFile/issues).
