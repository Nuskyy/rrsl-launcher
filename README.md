# RRSL Launcher

Launcher Windows (exécutable administrateur) pour préparer un poste en un clic sur **GO** :

1. **Désinstaller** les logiciels cochés (en silencieux quand c'est possible).
2. **Installer** les logiciels cochés, téléchargés chez l'éditeur avec vérification de la signature :
   Firefox (avec uBlock Origin), Chrome, VLC, 7-Zip, Acrobat Reader, LibreOffice, Thunderbird,
   ESET NOD32, Adobe Creative Cloud, Okular, OpenVPN GUI, OpenVPN Connect, NAPS2, ImageGlass.
3. **Support à distance** : télécharge et installe l'outil ASMI depuis startcontrol.com/asmifrance avec le code à 9 chiffres.
4. **Windows Update** lancé en parallèle, au premier plan.

## Mise à jour automatique

Au démarrage, le launcher consulte la dernière release de ce dépôt. Si son numéro est plus élevé
que celui du launcher, il télécharge l'exe joint, se remplace et redémarre.

## Publier une nouvelle version

Sur GitHub : **Releases → Draft a new release**, créer un tag `v1.2.0` (plus élevé que la version actuelle)
et cliquer sur **Publish release** (sans joindre de fichier). GitHub Actions compile l'exe et l'ajoute
à la release en quelques minutes.

Ou en ligne de commande :

```bash
git tag v1.2.0
git push origin v1.2.0
```

Le numéro du tag devient la version de l'exe ; il doit être plus élevé que la version actuelle.

## Compiler soi-même

```bash
pip install ziglang==0.17.1
./build.sh 1.2.0        # -> dist/RRSL Launcher.exe
```

Le code est dans `src/main.c` (Win32 natif en C, sans dépendance).
