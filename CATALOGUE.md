# Catalogue des logiciels (`catalogue.json`)

Le launcher relit ce fichier **à chaque démarrage** (sur la branche `main`). Modifier `catalogue.json`
directement sur GitHub suffit : tous les postes voient la nouvelle liste au lancement suivant,
sans changer l'exe. Si le fichier est illisible ou inaccessible, le launcher garde la dernière liste
valide qu'il a reçue.

> GitHub peut mettre jusqu'à 5 minutes à servir la nouvelle version du fichier.

## Une entrée

```json
{
  "nom": "Mozilla Firefox",
  "detection": "Mozilla Firefox",
  "source": "direct",
  "url": "https://download.mozilla.org/?product=firefox-latest-ssl&os=win64&lang=fr",
  "type": "exe",
  "arguments": "/S",
  "winget": "Mozilla.Firefox",
  "badge": "Fx",
  "couleur": "#FF7139"
}
```

| Champ | Rôle |
|---|---|
| `nom` | Nom affiché (obligatoire). |
| `detection` | Texte cherché dans les logiciels installés pour afficher « Déjà installé » (par défaut : `nom`). |
| `categorie` | Groupe sous lequel le logiciel apparaît dans la liste (en-tête repliable), ex. `Navigateurs`. Par défaut `Autres`. Les catégories s'affichent dans l'ordre où elles apparaissent dans ce fichier. |
| `source` | Comment trouver l'installeur, voir ci-dessous (obligatoire). |
| `url` | Lien de téléchargement (`https://` obligatoire). Pour les autres sources : lien de secours. |
| `type` | `exe`, `msi`, `zip` ou `msix` (paquet Microsoft Store `.msix` / `.msixbundle`, installé pour tous les utilisateurs du poste : il apparaît à leur prochaine ouverture de session). |
| `arguments` | Options d'installation silencieuse d'un `exe` ou du programme du `zip` (un `msi` est toujours installé avec `/qn`). |
| `winget` | Identifiant winget, utilisé en secours si le téléchargement direct échoue. |
| `icone` | Logo du logiciel (lien `https://` vers un png, ico…). Téléchargé une fois puis gardé 30 jours sur le poste. Si le logiciel est déjà installé, c'est son icône réelle qui est affichée. |
| `badge`, `couleur` | Initiales (1 à 3 caractères) et couleur `#RRGGBB` du badge affiché quand il n'y a pas de logo. |
| `ublock` | `true` : ajoute uBlock Origin (Firefox uniquement). |
| `executable_du_zip` | Type `zip` : programme à lancer après extraction (ex. `Set-up.exe`). |
| `attendre_les_processus_lances` | `false` : n'attendre que l'installeur, pas les programmes qu'il démarre. |

## Sources

| `source` | Champs en plus | Fonctionnement |
|---|---|---|
| `direct` | `url` | Télécharge `url`. |
| `github` | `depot`, `fichier_finit_par` | Dernière release du dépôt GitHub, premier fichier dont le nom finit par `fichier_finit_par`. |
| `page` | `page`, `lien_commence_par`, `lien_contient` (facultatif), `lien_finit_par` | Premier lien de la page qui correspond. |
| `vlc`, `7zip`, `acrobat`, `libreoffice`, `okular`, `openvpn` | — | Recherche intégrée au launcher de la dernière version de ce logiciel. |

Exemple d'ajout d'un logiciel publié sur GitHub :

```json
{
  "nom": "Notepad++",
  "detection": "Notepad++",
  "source": "github",
  "depot": "notepad-plus-plus/notepad-plus-plus",
  "fichier_finit_par": ".x64.exe",
  "type": "exe",
  "arguments": "/S",
  "winget": "Notepad++.Notepad++",
  "badge": "N+",
  "couleur": "#90E59A",
  "icone": "https://www.google.com/s2/favicons?sz=128&domain=notepad-plus-plus.org"
}
```

Tout installeur doit être **signé numériquement** par son éditeur, sinon le launcher refuse de le lancer.
