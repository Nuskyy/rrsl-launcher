/*
 * Launcher - un seul écran :
 *   1. cocher les logiciels installés à désinstaller
 *   2. cocher les logiciels à installer
 *   3. GO : désinstallation silencieuse puis installation silencieuse,
 *      Windows Update en parallèle si demandé.
 * Win32 natif, sans dépendance. Droits administrateur demandés par le manifeste.
 * Les installeurs sont téléchargés directement chez l'éditeur (signature vérifiée) ;
 * winget n'est utilisé qu'en secours s'il est présent.
 */
#define UNICODE
#define _UNICODE
#define COBJMACROS
#include <windows.h>
#include <commctrl.h>
#include <shlwapi.h>
#include <uxtheme.h>
#include <urlmon.h>
#include <wininet.h>
#include <wintrust.h>
#include <softpub.h>
#include <objbase.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <shellapi.h>
#include <shlobj.h>
#include <dwmapi.h>
#include <math.h>

#define IDC_LIST_APPS  101
#define IDC_SEARCH     102
#define IDC_REFRESH    103
#define IDC_LIST_PKGS  104
#define IDC_GO         105
#define IDC_PROGRESS   106
#define IDC_WU         109
#define IDC_CHECKUPD   110

#define WM_STATUS     (WM_APP + 1)   /* lParam = WCHAR* à libérer             */
#define WM_PKG_STATE  (WM_APP + 2)   /* wParam = index paquet, lParam = état   */
#define WM_APP_STATE  (WM_APP + 3)   /* wParam = index logiciel, lParam = état */
#define WM_PROGRESS   (WM_APP + 4)   /* wParam = étape terminée               */
#define WM_JOB_DONE   (WM_APP + 5)   /* lParam = résumé (WCHAR* à libérer)     */
#define WM_UPDATE_READY (WM_APP + 6) /* lParam = version (WCHAR* à libérer)    */

/* Version de ce launcher et dépôt GitHub où sont publiées les mises à jour */
#ifndef APP_VERSION
#define APP_VERSION  L"1.1.0"   /* remplacé à la compilation par le numéro du tag */
#endif
#define UPDATE_REPO  L"Nuskyy/rrsl-launcher"

#define UNINST_KEY L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall"
#define WINGET_ALREADY_INSTALLED 0x8A15002BUL
#define STEP_TIMEOUT (30 * 60 * 1000)

/* ------------------------------------------------------------------ */
/* Données                                                             */
/* ------------------------------------------------------------------ */

enum { AS_NONE, AS_WAIT, AS_RUN, AS_OK, AS_STILL, AS_FAIL };

typedef struct {
    WCHAR name[260];
    WCHAR version[64];
    WCHAR publisher[128];
    WCHAR uninst[1024];
    WCHAR quiet[1024];
    WCHAR cmd[1100];     /* commande réellement lancée */
    WCHAR icon[MAX_PATH + 16];
    int   img;
    BOOL  inno;
    BOOL  silent;        /* commande silencieuse connue */
    BOOL  checked;
    int   state;
} App;

enum { PS_NONE, PS_WAITING, PS_DOWNLOAD, PS_RUNNING, PS_OK, PS_FAILED };
enum { R_FIXED, R_VLC, R_7ZIP, R_ADOBE, R_LIBRE, R_OKULAR, R_OPENVPN, R_GITHUB, R_PAGE };
enum { T_EXE, T_MSI, T_ZIP, T_MSIX };
#define MAX_PKGS 64

/* Un logiciel du catalogue (catalogue.json sur GitHub, voir CATALOGUE.md) */
typedef struct {
    WCHAR   *name;          /* nom affiché                                  */
    WCHAR   *match;         /* texte cherché dans les logiciels installés   */
    WCHAR   *url;           /* URL fixe, ou URL de secours                  */
    WCHAR   *args;          /* arguments silencieux (exe)                   */
    WCHAR   *wingetId;      /* secours                                      */
    WCHAR   *ghRepo;        /* source github : propriétaire/dépôt           */
    WCHAR   *page;          /* source page : page où chercher le lien       */
    WCHAR   *exeInZip;      /* type zip : programme à lancer après extraction */
    WCHAR   *iconUrl;       /* logo du logiciel (png / ico), mis en cache   */
    char    *ghSuffix;      /* source github : fin du nom du fichier        */
    char    *pagePrefix, *pageContains, *pageSuffix;
    int      resolver;
    int      type;          /* T_EXE, T_MSI, T_ZIP                          */
    BOOL     waitChildren;  /* attendre aussi les processus lancés          */
    BOOL     ublock;        /* Firefox : ajouter uBlock Origin              */
    WCHAR    badge[4];
    COLORREF color;
    int      state;
    BOOL     installed;
    WCHAR    err[160];
    WCHAR    info[200];     /* fichier installé, pour le récapitulatif */
    WCHAR    category[64];  /* catégorie affichée (groupe de la liste)    */
} Pkg;

static Pkg  *g_pkgs;
static int   g_pkgCount;
static char *g_catText;     /* texte du catalogue en service */
#define PKG_COUNT g_pkgCount

/* Catalogue de secours, intégré à l'exe (copie de catalogue.json au moment de la compilation) */
static const char g_defaultCatalogue[] =
    "{\n"
    "  \"_aide\": \"Liste des logiciels proposés par RRSL Launcher. Modifier ce fichier sur GitHub suffit : les launchers le relisent à chaque démarrage. Voir CATALOGUE.md.\",\n"
    "  \"logiciels\": [\n"
    "    {\n"
    "      \"nom\": \"Mozilla Firefox\",\n"
    "      \"categorie\": \"Navigateurs\",\n"
    "      \"detection\": \"Mozilla Firefox\",\n"
    "      \"source\": \"direct\",\n"
    "      \"url\": \"https://download.mozilla.org/?product=firefox-latest-ssl&os=win64&lang=fr\",\n"
    "      \"type\": \"exe\",\n"
    "      \"arguments\": \"/S\",\n"
    "      \"winget\": \"Mozilla.Firefox\",\n"
    "      \"ublock\": true,\n"
    "      \"badge\": \"Fx\",\n"
    "      \"couleur\": \"#FF7139\",\n"
    "      \"icone\": \"https://cdn.jsdelivr.net/gh/homarr-labs/dashboard-icons/png/firefox.png\"\n"
    "    },\n"
    "    {\n"
    "      \"nom\": \"Google Chrome\",\n"
    "      \"categorie\": \"Navigateurs\",\n"
    "      \"detection\": \"Google Chrome\",\n"
    "      \"source\": \"direct\",\n"
    "      \"url\": \"https://dl.google.com/chrome/install/googlechromestandaloneenterprise64.msi\",\n"
    "      \"type\": \"msi\",\n"
    "      \"winget\": \"Google.Chrome\",\n"
    "      \"badge\": \"C\",\n"
    "      \"couleur\": \"#1A73E8\",\n"
    "      \"icone\": \"https://cdn.jsdelivr.net/gh/homarr-labs/dashboard-icons/png/google-chrome.png\"\n"
    "    },\n"
    "    {\n"
    "      \"nom\": \"Vivaldi\",\n"
    "      \"categorie\": \"Navigateurs\",\n"
    "      \"detection\": \"Vivaldi\",\n"
    "      \"source\": \"page\",\n"
    "      \"page\": \"https://vivaldi.com/download/\",\n"
    "      \"lien_commence_par\": \"https://downloads.vivaldi.com/stable/Vivaldi.\",\n"
    "      \"lien_finit_par\": \".x64.exe\",\n"
    "      \"url\": \"https://downloads.vivaldi.com/stable/Vivaldi.8.3.4191.57.x64.exe\",\n"
    "      \"type\": \"exe\",\n"
    "      \"arguments\": \"--vivaldi-silent --do-not-launch-chrome --system-level\",\n"
    "      \"winget\": \"Vivaldi.Vivaldi\",\n"
    "      \"badge\": \"Vi\",\n"
    "      \"couleur\": \"#EF3939\",\n"
    "      \"icone\": \"https://www.google.com/s2/favicons?sz=128&domain=vivaldi.com\"\n"
    "    },\n"
    "    {\n"
    "      \"nom\": \"Brave\",\n"
    "      \"categorie\": \"Navigateurs\",\n"
    "      \"detection\": \"Brave\",\n"
    "      \"source\": \"direct\",\n"
    "      \"url\": \"https://brave-browser-downloads.s3.brave.com/latest/brave_installer-x64.exe\",\n"
    "      \"type\": \"exe\",\n"
    "      \"arguments\": \"--install --silent --system-level\",\n"
    "      \"winget\": \"Brave.Brave\",\n"
    "      \"badge\": \"B\",\n"
    "      \"couleur\": \"#FB542B\",\n"
    "      \"icone\": \"https://www.google.com/s2/favicons?sz=128&domain=brave.com\"\n"
    "    },\n"
    "    {\n"
    "      \"nom\": \"DuckDuckGo\",\n"
    "      \"categorie\": \"Navigateurs\",\n"
    "      \"detection\": \"DuckDuckGo\",\n"
    "      \"source\": \"direct\",\n"
    "      \"url\": \"https://staticcdn.duckduckgo.com/windows-desktop-browser/help-pages/DuckDuckGo.msixbundle\",\n"
    "      \"type\": \"msix\",\n"
    "      \"winget\": \"DuckDuckGo.DesktopBrowser\",\n"
    "      \"badge\": \"D\",\n"
    "      \"couleur\": \"#DE5833\",\n"
    "      \"icone\": \"https://www.google.com/s2/favicons?sz=128&domain=duckduckgo.com\"\n"
    "    },\n"
    "    {\n"
    "      \"nom\": \"VLC media player\",\n"
    "      \"categorie\": \"Multimédia & création\",\n"
    "      \"detection\": \"VLC media player\",\n"
    "      \"source\": \"vlc\",\n"
    "      \"url\": \"https://download.videolan.org/pub/videolan/vlc/3.0.23/win64/vlc-3.0.23-win64.exe\",\n"
    "      \"type\": \"exe\",\n"
    "      \"arguments\": \"/L=1036 /S\",\n"
    "      \"winget\": \"VideoLAN.VLC\",\n"
    "      \"badge\": \"V\",\n"
    "      \"couleur\": \"#FF8800\",\n"
    "      \"icone\": \"https://www.google.com/s2/favicons?sz=128&domain=videolan.org\"\n"
    "    },\n"
    "    {\n"
    "      \"nom\": \"7-Zip\",\n"
    "      \"categorie\": \"Sécurité & système\",\n"
    "      \"detection\": \"7-Zip\",\n"
    "      \"source\": \"github\",\n"
    "      \"depot\": \"ip7z/7zip\",\n"
    "      \"fichier_finit_par\": \"-x64.exe\",\n"
    "      \"url\": \"https://github.com/ip7z/7zip/releases/download/26.06/7z2606-x64.exe\",\n"
    "      \"type\": \"exe\",\n"
    "      \"arguments\": \"/S\",\n"
    "      \"winget\": \"7zip.7zip\",\n"
    "      \"badge\": \"7z\",\n"
    "      \"couleur\": \"#3C3C3C\",\n"
    "      \"icone\": \"https://cdn.jsdelivr.net/gh/homarr-labs/dashboard-icons/png/7zip.png\"\n"
    "    },\n"
    "    {\n"
    "      \"nom\": \"Adobe Acrobat Reader\",\n"
    "      \"categorie\": \"Bureautique & PDF\",\n"
    "      \"detection\": \"Adobe Acrobat\",\n"
    "      \"source\": \"acrobat\",\n"
    "      \"type\": \"exe\",\n"
    "      \"arguments\": \"/sAll /rs /rps /msi EULA_ACCEPT=YES\",\n"
    "      \"winget\": \"Adobe.Acrobat.Reader.64-bit\",\n"
    "      \"badge\": \"A\",\n"
    "      \"couleur\": \"#D7282F\",\n"
    "      \"icone\": \"https://www.google.com/s2/favicons?sz=128&domain=acrobat.adobe.com\"\n"
    "    },\n"
    "    {\n"
    "      \"nom\": \"LibreOffice\",\n"
    "      \"categorie\": \"Bureautique & PDF\",\n"
    "      \"detection\": \"LibreOffice\",\n"
    "      \"source\": \"libreoffice\",\n"
    "      \"type\": \"msi\",\n"
    "      \"winget\": \"TheDocumentFoundation.LibreOffice\",\n"
    "      \"badge\": \"L\",\n"
    "      \"couleur\": \"#18A303\",\n"
    "      \"icone\": \"https://cdn.jsdelivr.net/gh/homarr-labs/dashboard-icons/png/libreoffice.png\"\n"
    "    },\n"
    "    {\n"
    "      \"nom\": \"Mozilla Thunderbird\",\n"
    "      \"categorie\": \"Communication\",\n"
    "      \"detection\": \"Mozilla Thunderbird\",\n"
    "      \"source\": \"direct\",\n"
    "      \"url\": \"https://download.mozilla.org/?product=thunderbird-latest-ssl&os=win64&lang=fr\",\n"
    "      \"type\": \"exe\",\n"
    "      \"arguments\": \"/S\",\n"
    "      \"winget\": \"Mozilla.Thunderbird\",\n"
    "      \"badge\": \"T\",\n"
    "      \"couleur\": \"#0A84FF\",\n"
    "      \"icone\": \"https://cdn.jsdelivr.net/gh/homarr-labs/dashboard-icons/png/thunderbird.png\"\n"
    "    },\n"
    "    {\n"
    "      \"nom\": \"ESET NOD32 Antivirus\",\n"
    "      \"categorie\": \"Sécurité & système\",\n"
    "      \"detection\": \"ESET\",\n"
    "      \"source\": \"direct\",\n"
    "      \"url\": \"https://download.eset.com/com/eset/apps/home/eav/windows/latest/eav_nt64.exe\",\n"
    "      \"type\": \"exe\",\n"
    "      \"arguments\": \"--silent --accepteula --language 1036 --msi-property-ehs PRODUCTTYPE=eav\",\n"
    "      \"winget\": \"ESET.Nod32\",\n"
    "      \"badge\": \"E\",\n"
    "      \"couleur\": \"#0096A0\",\n"
    "      \"icone\": \"https://www.google.com/s2/favicons?sz=128&domain=eset.com\"\n"
    "    },\n"
    "    {\n"
    "      \"nom\": \"Adobe Creative Cloud\",\n"
    "      \"categorie\": \"Multimédia & création\",\n"
    "      \"detection\": \"Adobe Creative Cloud\",\n"
    "      \"source\": \"page\",\n"
    "      \"page\": \"https://helpx.adobe.com/download-install/apps/download-install-apps/creative-cloud-apps/download-creative-cloud-desktop-app-using-direct-links.html\",\n"
    "      \"lien_commence_par\": \"https://ccmdls.adobe.com/AdobeProducts/StandaloneBuilds/ACCC/\",\n"
    "      \"lien_contient\": \"/win64/\",\n"
    "      \"lien_finit_par\": \".zip\",\n"
    "      \"url\": \"https://ccmdls.adobe.com/AdobeProducts/StandaloneBuilds/ACCC/ESD/6.11.1/1.9/win64/ACCCx6_11_1_1_9.zip\",\n"
    "      \"type\": \"zip\",\n"
    "      \"executable_du_zip\": \"Set-up.exe\",\n"
    "      \"arguments\": \"--silent\",\n"
    "      \"attendre_les_processus_lances\": false,\n"
    "      \"winget\": \"Adobe.CreativeCloud\",\n"
    "      \"badge\": \"Cc\",\n"
    "      \"couleur\": \"#DA1F26\",\n"
    "      \"icone\": \"https://www.google.com/s2/favicons?sz=128&domain=creativecloud.adobe.com\"\n"
    "    },\n"
    "    {\n"
    "      \"nom\": \"Okular\",\n"
    "      \"categorie\": \"Bureautique & PDF\",\n"
    "      \"detection\": \"Okular\",\n"
    "      \"source\": \"okular\",\n"
    "      \"type\": \"exe\",\n"
    "      \"arguments\": \"/S /AllUsers\",\n"
    "      \"winget\": \"KDE.Okular\",\n"
    "      \"badge\": \"O\",\n"
    "      \"couleur\": \"#1D99F3\",\n"
    "      \"icone\": \"https://www.google.com/s2/favicons?sz=128&domain=okular.kde.org\"\n"
    "    },\n"
    "    {\n"
    "      \"nom\": \"OpenVPN GUI\",\n"
    "      \"categorie\": \"Cloud & réseau\",\n"
    "      \"detection\": \"OpenVPN 2\",\n"
    "      \"source\": \"openvpn\",\n"
    "      \"type\": \"msi\",\n"
    "      \"winget\": \"OpenVPNTechnologies.OpenVPN\",\n"
    "      \"badge\": \"Ov\",\n"
    "      \"couleur\": \"#EA7E20\",\n"
    "      \"icone\": \"https://cdn.jsdelivr.net/gh/homarr-labs/dashboard-icons/png/openvpn.png\"\n"
    "    },\n"
    "    {\n"
    "      \"nom\": \"OpenVPN Connect\",\n"
    "      \"categorie\": \"Cloud & réseau\",\n"
    "      \"detection\": \"OpenVPN Connect\",\n"
    "      \"source\": \"direct\",\n"
    "      \"url\": \"https://openvpn.net/downloads/openvpn-connect-v3-windows.msi\",\n"
    "      \"type\": \"msi\",\n"
    "      \"winget\": \"OpenVPNTechnologies.OpenVPNConnect\",\n"
    "      \"badge\": \"Oc\",\n"
    "      \"couleur\": \"#C2410C\",\n"
    "      \"icone\": \"https://cdn.jsdelivr.net/gh/homarr-labs/dashboard-icons/png/openvpn.png\"\n"
    "    },\n"
    "    {\n"
    "      \"nom\": \"NAPS2\",\n"
    "      \"categorie\": \"Bureautique & PDF\",\n"
    "      \"detection\": \"NAPS2\",\n"
    "      \"source\": \"github\",\n"
    "      \"depot\": \"cyanfish/naps2\",\n"
    "      \"fichier_finit_par\": \"-win-x64.msi\",\n"
    "      \"type\": \"msi\",\n"
    "      \"winget\": \"Cyanfish.NAPS2\",\n"
    "      \"badge\": \"N\",\n"
    "      \"couleur\": \"#2E7D32\",\n"
    "      \"icone\": \"https://www.google.com/s2/favicons?sz=128&domain=naps2.com\"\n"
    "    },\n"
    "    {\n"
    "      \"nom\": \"ImageGlass\",\n"
    "      \"categorie\": \"Multimédia & création\",\n"
    "      \"detection\": \"ImageGlass\",\n"
    "      \"source\": \"github\",\n"
    "      \"depot\": \"d2phap/ImageGlass\",\n"
    "      \"fichier_finit_par\": \"_win-x64.msi\",\n"
    "      \"type\": \"msi\",\n"
    "      \"winget\": \"DuongDieuPhap.ImageGlass\",\n"
    "      \"badge\": \"Ig\",\n"
    "      \"couleur\": \"#7C3AED\",\n"
    "      \"icone\": \"https://www.google.com/s2/favicons?sz=128&domain=imageglass.org\"\n"
    "    },\n"
    "    {\n"
    "      \"nom\": \"Steam\",\n"
    "      \"categorie\": \"Jeux\",\n"
    "      \"detection\": \"Steam\",\n"
    "      \"source\": \"direct\",\n"
    "      \"url\": \"https://cdn.akamai.steamstatic.com/client/installer/SteamSetup.exe\",\n"
    "      \"type\": \"exe\",\n"
    "      \"arguments\": \"/S\",\n"
    "      \"attendre_les_processus_lances\": false,\n"
    "      \"winget\": \"Valve.Steam\",\n"
    "      \"badge\": \"St\",\n"
    "      \"couleur\": \"#1B2838\",\n"
    "      \"icone\": \"https://www.google.com/s2/favicons?sz=128&domain=steampowered.com\"\n"
    "    },\n"
    "    {\n"
    "      \"nom\": \"Notepad++\",\n"
    "      \"categorie\": \"Bureautique & PDF\",\n"
    "      \"detection\": \"Notepad++\",\n"
    "      \"source\": \"github\",\n"
    "      \"depot\": \"notepad-plus-plus/notepad-plus-plus\",\n"
    "      \"fichier_finit_par\": \".Installer.x64.exe\",\n"
    "      \"type\": \"exe\",\n"
    "      \"arguments\": \"/S\",\n"
    "      \"winget\": \"Notepad++.Notepad++\",\n"
    "      \"badge\": \"N+\",\n"
    "      \"couleur\": \"#90E59A\",\n"
    "      \"icone\": \"https://www.google.com/s2/favicons?sz=128&domain=notepad-plus-plus.org\"\n"
    "    },\n"
    "    {\n"
    "      \"nom\": \"Zoom Workplace\",\n"
    "      \"categorie\": \"Communication\",\n"
    "      \"detection\": \"Zoom\",\n"
    "      \"source\": \"direct\",\n"
    "      \"url\": \"https://zoom.us/client/latest/ZoomInstallerFull.msi?archType=x64\",\n"
    "      \"type\": \"msi\",\n"
    "      \"winget\": \"Zoom.Zoom\",\n"
    "      \"badge\": \"Z\",\n"
    "      \"couleur\": \"#0B5CFF\",\n"
    "      \"icone\": \"https://www.google.com/s2/favicons?sz=128&domain=zoom.us\"\n"
    "    },\n"
    "    {\n"
    "      \"nom\": \"TreeSize Free\",\n"
    "      \"categorie\": \"Sécurité & système\",\n"
    "      \"detection\": \"TreeSize Free\",\n"
    "      \"source\": \"direct\",\n"
    "      \"url\": \"https://www.jam-software.com/treesize_free/TreeSizeFreeSetup.exe\",\n"
    "      \"type\": \"exe\",\n"
    "      \"arguments\": \"/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP-\",\n"
    "      \"winget\": \"JAMSoftware.TreeSize.Free\",\n"
    "      \"badge\": \"TS\",\n"
    "      \"couleur\": \"#2E7D32\",\n"
    "      \"icone\": \"https://www.google.com/s2/favicons?sz=128&domain=jam-software.com\"\n"
    "    },\n"
    "    {\n"
    "      \"nom\": \"HWiNFO\",\n"
    "      \"categorie\": \"Sécurité & système\",\n"
    "      \"detection\": \"HWiNFO\",\n"
    "      \"source\": \"page\",\n"
    "      \"page\": \"https://www.hwinfo.com/download/\",\n"
    "      \"lien_commence_par\": \"https://www.hwinfo.com/files/hwi64_\",\n"
    "      \"lien_finit_par\": \".exe\",\n"
    "      \"url\": \"https://www.hwinfo.com/files/hwi64_860.exe\",\n"
    "      \"type\": \"exe\",\n"
    "      \"arguments\": \"/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP-\",\n"
    "      \"attendre_les_processus_lances\": false,\n"
    "      \"winget\": \"REALiX.HWiNFO\",\n"
    "      \"badge\": \"Hw\",\n"
    "      \"couleur\": \"#0F6CBD\",\n"
    "      \"icone\": \"https://www.google.com/s2/favicons?sz=128&domain=hwinfo.com\"\n"
    "    },\n"
    "    {\n"
    "      \"nom\": \"AnyDesk\",\n"
    "      \"categorie\": \"Sécurité & système\",\n"
    "      \"detection\": \"AnyDesk\",\n"
    "      \"source\": \"direct\",\n"
    "      \"url\": \"https://download.anydesk.com/AnyDesk.exe\",\n"
    "      \"type\": \"exe\",\n"
    "      \"arguments\": \"--install \\\"C:\\\\Program Files (x86)\\\\AnyDesk\\\" --start-with-win --create-shortcuts --create-desktop-icon --silent\",\n"
    "      \"attendre_les_processus_lances\": false,\n"
    "      \"winget\": \"AnyDesk.AnyDesk\",\n"
    "      \"badge\": \"Ad\",\n"
    "      \"couleur\": \"#EF443B\",\n"
    "      \"icone\": \"https://www.google.com/s2/favicons?sz=128&domain=anydesk.com\"\n"
    "    },\n"
    "    {\n"
    "      \"nom\": \"Dropbox\",\n"
    "      \"categorie\": \"Cloud & réseau\",\n"
    "      \"detection\": \"Dropbox\",\n"
    "      \"source\": \"direct\",\n"
    "      \"url\": \"https://www.dropbox.com/download?full=1&plat=win\",\n"
    "      \"type\": \"exe\",\n"
    "      \"arguments\": \"/NOLAUNCH\",\n"
    "      \"attendre_les_processus_lances\": false,\n"
    "      \"winget\": \"Dropbox.Dropbox\",\n"
    "      \"badge\": \"Db\",\n"
    "      \"couleur\": \"#0061FF\",\n"
    "      \"icone\": \"https://www.google.com/s2/favicons?sz=128&domain=dropbox.com\"\n"
    "    }\n"
    "  ]\n"
    "}\n";

/* ---- lecture JSON minimale ---- */

typedef struct { const char *p; } JP;

static void JWs(JP *j)
{
    while (*j->p == ' ' || *j->p == '\t' || *j->p == '\r' || *j->p == '\n') j->p++;
}

static int JHex(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Chaîne JSON -> UTF-8 dans out (tronquée à cap) */
static BOOL JString(JP *j, char *out, int cap)
{
    int n = 0;
    JWs(j);
    if (*j->p != '"') return FALSE;
    j->p++;
    while (*j->p && *j->p != '"') {
        unsigned cp;
        char c = *j->p++;
        if (c != '\\') { if (n < cap - 1) out[n++] = c; continue; }
        c = *j->p++;
        switch (c) {
        case 'n': cp = '\n'; break;
        case 't': cp = '\t'; break;
        case 'r': cp = '\r'; break;
        case 'b': cp = '\b'; break;
        case 'f': cp = '\f'; break;
        case 'u': {
            int h[4];
            for (int k = 0; k < 4; k++) { h[k] = JHex(j->p[k]); if (h[k] < 0) return FALSE; }
            cp = (unsigned)((h[0] << 12) | (h[1] << 8) | (h[2] << 4) | h[3]);
            j->p += 4;
            break;
        }
        case 0: return FALSE;
        default: cp = (unsigned char)c; break;
        }
        if (cp < 0x80) { if (n < cap - 1) out[n++] = (char)cp; }
        else if (cp < 0x800) { if (n < cap - 2) { out[n++] = (char)(0xC0 | (cp >> 6)); out[n++] = (char)(0x80 | (cp & 0x3F)); } }
        else if (n < cap - 3) {
            out[n++] = (char)(0xE0 | (cp >> 12));
            out[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[n++] = (char)(0x80 | (cp & 0x3F));
        }
    }
    if (*j->p != '"') return FALSE;
    j->p++;
    out[n] = 0;
    return TRUE;
}

static BOOL JSkip(JP *j, int depth)
{
    char tmp[8];
    JWs(j);
    if (depth > 32) return FALSE;
    if (*j->p == '"') {
        const char *save = j->p;
        char *big = (char *)malloc(65536);
        BOOL ok = big && JString(j, big, 65536);
        free(big);
        if (!ok) j->p = save;
        return ok;
    }
    if (*j->p == '{' || *j->p == '[') {
        char close = *j->p == '{' ? '}' : ']';
        BOOL obj = *j->p == '{';
        j->p++;
        JWs(j);
        if (*j->p == close) { j->p++; return TRUE; }
        for (;;) {
            if (obj) {
                if (!JSkip(j, depth + 1)) return FALSE;
                JWs(j);
                if (*j->p != ':') return FALSE;
                j->p++;
            }
            if (!JSkip(j, depth + 1)) return FALSE;
            JWs(j);
            if (*j->p == ',') { j->p++; continue; }
            if (*j->p == close) { j->p++; return TRUE; }
            return FALSE;
        }
    }
    (void)tmp;
    if (!*j->p) return FALSE;
    while (*j->p && *j->p != ',' && *j->p != '}' && *j->p != ']' && *j->p != ' ' && *j->p != '\n' && *j->p != '\r' && *j->p != '\t')
        j->p++;
    return TRUE;
}

static WCHAR *WDupUtf8(const char *u)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, u, -1, NULL, 0);
    WCHAR *w = (WCHAR *)malloc((size_t)(n > 0 ? n : 1) * sizeof(WCHAR));
    if (!w) return NULL;
    if (n <= 0 || !MultiByteToWideChar(CP_UTF8, 0, u, -1, w, n)) w[0] = 0;
    return w;
}

static void FreePkg(Pkg *p)
{
    free(p->name); free(p->match); free(p->url); free(p->args); free(p->wingetId);
    free(p->ghRepo); free(p->page); free(p->exeInZip); free(p->iconUrl);
    free(p->ghSuffix); free(p->pagePrefix); free(p->pageContains); free(p->pageSuffix);
    ZeroMemory(p, sizeof(*p));
}

static void FreePkgs(Pkg *a, int n)
{
    if (!a) return;
    for (int i = 0; i < n; i++) FreePkg(&a[i]);
    free(a);
}

static BOOL IsHttps(const char *u) { return u && !strncmp(u, "https://", 8); }

/* Lit un objet « logiciel ». FALSE si l'objet est mal formé (lecture arrêtée). *ok : entrée utilisable. */
static BOOL ParsePkgObject(JP *j, Pkg *p, BOOL *ok)
{
    char key[64], *val = (char *)malloc(4096);
    char source[32] = "", type[16] = "exe", color[16] = "", badge[16] = "";
    char nom[256] = "", det[256] = "", url[2048] = "", args[1024] = "", winget[128] = "";
    char depot[128] = "", suffix[128] = "", page[2048] = "", lp[512] = "", lc[256] = "", lf[64] = "";
    char exe[128] = "", icone[1024] = "", categorie[64] = "";
    BOOL waitKids = TRUE, ublock = FALSE;

    *ok = FALSE;
    ZeroMemory(p, sizeof(*p));
    if (!val) return FALSE;
    JWs(j);
    if (*j->p != '{') { free(val); return FALSE; }
    j->p++;
    JWs(j);
    if (*j->p == '}') { j->p++; free(val); return TRUE; }
    for (;;) {
        if (!JString(j, key, sizeof(key))) { free(val); return FALSE; }
        JWs(j);
        if (*j->p != ':') { free(val); return FALSE; }
        j->p++;
        JWs(j);
        if (*j->p == '"') {
            if (!JString(j, val, 4096)) { free(val); return FALSE; }
#define TAKE(k, dst) else if (!strcmp(key, k)) lstrcpynA(dst, val, (int)sizeof(dst))
            if (0) {}
            TAKE("nom", nom); TAKE("detection", det); TAKE("source", source); TAKE("url", url);
            TAKE("type", type); TAKE("arguments", args); TAKE("winget", winget); TAKE("depot", depot);
            TAKE("fichier_finit_par", suffix); TAKE("page", page); TAKE("lien_commence_par", lp);
            TAKE("lien_contient", lc); TAKE("lien_finit_par", lf); TAKE("executable_du_zip", exe);
            TAKE("badge", badge); TAKE("couleur", color); TAKE("icone", icone);
            TAKE("categorie", categorie);
#undef TAKE
        } else if (!strncmp(j->p, "true", 4) || !strncmp(j->p, "false", 5)) {
            BOOL b = *j->p == 't';
            j->p += b ? 4 : 5;
            if (!strcmp(key, "ublock")) ublock = b;
            else if (!strcmp(key, "attendre_les_processus_lances")) waitKids = b;
        } else if (!JSkip(j, 1)) { free(val); return FALSE; }
        JWs(j);
        if (*j->p == ',') { j->p++; JWs(j); continue; }
        if (*j->p == '}') { j->p++; break; }
        free(val);
        return FALSE;
    }
    free(val);

    if (!nom[0]) return TRUE;
    if (!strcmp(source, "direct")) p->resolver = R_FIXED;
    else if (!strcmp(source, "vlc")) p->resolver = R_VLC;
    else if (!strcmp(source, "7zip")) p->resolver = R_7ZIP;
    else if (!strcmp(source, "acrobat")) p->resolver = R_ADOBE;
    else if (!strcmp(source, "libreoffice")) p->resolver = R_LIBRE;
    else if (!strcmp(source, "okular")) p->resolver = R_OKULAR;
    else if (!strcmp(source, "openvpn")) p->resolver = R_OPENVPN;
    else if (!strcmp(source, "github")) p->resolver = R_GITHUB;
    else if (!strcmp(source, "page")) p->resolver = R_PAGE;
    else return TRUE;                                   /* source inconnue : ignoré */
    if (url[0] && !IsHttps(url)) return TRUE;
    if (page[0] && !IsHttps(page)) return TRUE;
    if (p->resolver == R_FIXED && !url[0]) return TRUE;
    if (p->resolver == R_GITHUB && (!depot[0] || !suffix[0])) return TRUE;
    if (p->resolver == R_PAGE && (!page[0] || !IsHttps(lp) || !lf[0])) return TRUE;

    p->type = !lstrcmpiA(type, "msi") ? T_MSI : !lstrcmpiA(type, "zip") ? T_ZIP :
              !lstrcmpiA(type, "msix") ? T_MSIX : !lstrcmpiA(type, "exe") ? T_EXE : -1;
    if (p->type < 0) return TRUE;                       /* type inconnu : ignoré */
    if (p->type == T_ZIP && !exe[0]) return TRUE;
    p->name = WDupUtf8(nom);
    p->match = WDupUtf8(det[0] ? det : nom);
    p->url = url[0] ? WDupUtf8(url) : NULL;
    p->args = WDupUtf8(args);
    p->wingetId = winget[0] ? WDupUtf8(winget) : NULL;
    p->ghRepo = depot[0] ? WDupUtf8(depot) : NULL;
    p->page = page[0] ? WDupUtf8(page) : NULL;
    p->exeInZip = exe[0] ? WDupUtf8(exe) : NULL;
    p->iconUrl = IsHttps(icone) ? WDupUtf8(icone) : NULL;
    MultiByteToWideChar(CP_UTF8, 0, categorie[0] ? categorie : "Autres", -1, p->category, 64);
    p->ghSuffix = suffix[0] ? _strdup(suffix) : NULL;
    p->pagePrefix = lp[0] ? _strdup(lp) : NULL;
    p->pageContains = lc[0] ? _strdup(lc) : NULL;
    p->pageSuffix = lf[0] ? _strdup(lf) : NULL;
    p->waitChildren = waitKids;
    p->ublock = ublock;
    {
        WCHAR *b = WDupUtf8(badge[0] ? badge : "?");
        if (b) { lstrcpynW(p->badge, b, 4); free(b); }
        if (!badge[0] && p->name) { p->badge[0] = p->name[0]; p->badge[1] = 0; }
    }
    p->color = RGB(37, 99, 235);
    if (color[0] == '#' && strlen(color) == 7) {
        int v[6], good = 1;
        for (int k = 0; k < 6; k++) { v[k] = JHex(color[1 + k]); if (v[k] < 0) good = 0; }
        if (good) p->color = RGB(v[0] * 16 + v[1], v[2] * 16 + v[3], v[4] * 16 + v[5]);
    }
    if (!p->name || !p->match || !p->args) { FreePkg(p); return TRUE; }
    *ok = TRUE;
    return TRUE;
}

/* Catalogue JSON -> tableau de logiciels. FALSE si rien d'utilisable. */
static BOOL ParseCatalogue(const char *txt, Pkg **out, int *count)
{
    JP j = { txt };
    char key[64];
    Pkg *arr = (Pkg *)calloc(MAX_PKGS, sizeof(Pkg));
    int n = 0;
    BOOL found = FALSE;

    if (!arr || !txt) { free(arr); return FALSE; }
    if ((unsigned char)j.p[0] == 0xEF && (unsigned char)j.p[1] == 0xBB && (unsigned char)j.p[2] == 0xBF) j.p += 3;
    JWs(&j);
    if (*j.p != '{') { free(arr); return FALSE; }
    j.p++;
    JWs(&j);
    while (*j.p && *j.p != '}') {
        if (!JString(&j, key, sizeof(key))) break;
        JWs(&j);
        if (*j.p != ':') break;
        j.p++;
        JWs(&j);
        if (!strcmp(key, "logiciels") && *j.p == '[') {
            found = TRUE;
            j.p++;
            JWs(&j);
            while (*j.p && *j.p != ']') {
                Pkg tmp;
                BOOL ok;
                if (!ParsePkgObject(&j, &tmp, &ok)) { FreePkgs(arr, n); return FALSE; }
                if (ok && n < MAX_PKGS) arr[n++] = tmp;
                else if (ok) FreePkg(&tmp);
                JWs(&j);
                if (*j.p == ',') { j.p++; JWs(&j); }
            }
            if (*j.p == ']') j.p++;
        } else if (!JSkip(&j, 1)) break;
        JWs(&j);
        if (*j.p == ',') { j.p++; JWs(&j); }
    }
    if (!found || n == 0) { FreePkgs(arr, n); return FALSE; }
    *out = arr;
    *count = n;
    return TRUE;
}

typedef struct {
    int   app;
    WCHAR name[260];
    WCHAR cmd[1100];
} UItem;

typedef struct {
    int    nU;
    UItem *u;
    int    nI;
    int    idx[MAX_PKGS];
} GoJob;


static HINSTANCE g_hInst;
static HWND  g_hMain;
static HWND  g_hApps, g_hSearch, g_hRefresh, g_hCheckUpd;
static BOOL  g_checking = FALSE;
static HWND  g_hPkgs, g_hGo;
static HWND  g_hWU;
static WCHAR g_status[256];
static int   g_progPos, g_progMax;
static RECT  g_rcFooter;
typedef struct { int x, y, w; int num; const WCHAR *title; int count; const WCHAR *pill; } Section;
static Section g_sec[3] = {
    { 0, 0, 0, 1, L"Logiciels à désinstaller", 0, NULL },
    { 0, 0, 0, 2, L"Logiciels à installer", 0, NULL },
    { 0, 0, 0, 3, L"Mises à jour Windows", -1, NULL },
};
static void BuildAppImages(void);
static void BuildPkgImages(void);
static BOOL IconCacheFile(const WCHAR *url, WCHAR *out);
static void StartIconDownload(void);
static BOOL  g_pendingWU = FALSE;
static HFONT g_hFont, g_hBold, g_hBig;
static int   g_dpi = 96;
static App  *g_apps;
static int   g_appCount, g_appCap;
static int   g_sortCol = 0;
static BOOL  g_sortDesc = FALSE;
static BOOL  g_busy = FALSE;
static BOOL  g_populating = FALSE;

static int S(int v) { return MulDiv(v, g_dpi, 96); }

/* ------------------------------------------------------------------ */
/* Registre                                                            */
/* ------------------------------------------------------------------ */

static BOOL RegStr(HKEY hk, const WCHAR *value, WCHAR *out, DWORD cch)
{
    WCHAR tmp[2048];
    DWORD type = 0, cb = sizeof(tmp) - sizeof(WCHAR);
    out[0] = 0;
    if (RegQueryValueExW(hk, value, NULL, &type, (LPBYTE)tmp, &cb) != ERROR_SUCCESS)
        return FALSE;
    if (type != REG_SZ && type != REG_EXPAND_SZ)
        return FALSE;
    tmp[cb / sizeof(WCHAR)] = 0;
    if (type == REG_EXPAND_SZ) {
        WCHAR exp[2048];
        DWORD n = ExpandEnvironmentStringsW(tmp, exp, 2048);
        if (n > 0 && n <= 2048)
            lstrcpynW(tmp, exp, 2048);
    }
    lstrcpynW(out, tmp, (int)cch);
    StrTrimW(out, L" \t\r\n");
    return out[0] != 0;
}

static BOOL RegDw(HKEY hk, const WCHAR *value, DWORD *out)
{
    DWORD type = 0, cb = sizeof(DWORD), v = 0;
    if (RegQueryValueExW(hk, value, NULL, &type, (LPBYTE)&v, &cb) != ERROR_SUCCESS || type != REG_DWORD)
        return FALSE;
    *out = v;
    return TRUE;
}

/* Nom du fichier exécutable au début d'une ligne de commande */
static void ExeName(const WCHAR *cmd, WCHAR *out, int cch)
{
    WCHAR path[1024];
    const WCHAR *s = cmd;
    int n;
    while (*s == L' ') s++;
    if (*s == L'"') {
        const WCHAR *e;
        s++;
        e = wcschr(s, L'"');
        n = e ? (int)(e - s) : (int)wcslen(s);
    } else {
        const WCHAR *e = StrStrIW(s, L".exe");
        n = e ? (int)(e - s) + 4 : (int)wcslen(s);
    }
    if (n > 1023) n = 1023;
    lstrcpynW(path, s, n + 1);
    lstrcpynW(out, PathFindFileNameW(path), cch);
}

/* Construit la commande de désinstallation, silencieuse si possible */
static void BuildCmd(App *a)
{
    WCHAR exe[260];
    a->silent = TRUE;

    if (a->quiet[0]) {
        lstrcpynW(a->cmd, a->quiet, 1100);
        return;
    }
    if (StrStrIW(a->uninst, L"msiexec")) {
        const WCHAR *g = wcschr(a->uninst, L'{');
        const WCHAR *e = g ? wcschr(g, L'}') : NULL;
        if (g && e && e - g < 60) {
            WCHAR guid[64];
            lstrcpynW(guid, g, (int)(e - g) + 2);
            wnsprintfW(a->cmd, 1100, L"MsiExec.exe /X%s /qn /norestart", guid);
            return;
        }
    }
    ExeName(a->uninst, exe, 260);
    if (a->inno || !StrCmpNIW(exe, L"unins0", 6)) {
        wnsprintfW(a->cmd, 1100, L"%s /VERYSILENT /SUPPRESSMSGBOXES /NORESTART", a->uninst);
    } else if (!lstrcmpiW(exe, L"setup.exe") && StrStrIW(a->uninst, L"--uninstall")) {
        wnsprintfW(a->cmd, 1100, L"%s --force-uninstall", a->uninst);     /* Chrome */
    } else if (!lstrcmpiW(exe, L"helper.exe") || !StrCmpNIW(exe, L"uninst", 6)) {
        wnsprintfW(a->cmd, 1100, L"%s /S", a->uninst);                    /* NSIS, Firefox */
    } else {
        lstrcpynW(a->cmd, a->uninst, 1100);
        a->silent = FALSE;
    }
}

/* Lit une entrée de désinstallation. FALSE si elle doit être ignorée. */
static BOOL ReadEntry(HKEY hs, const WCHAR *sub, App *a)
{
    WCHAR tmp[256];
    DWORD dw = 0, msi = 0;
    size_t sl;

    ZeroMemory(a, sizeof(*a));
    if (!RegStr(hs, L"DisplayName", a->name, 260)) return FALSE;
    if (RegDw(hs, L"SystemComponent", &dw) && dw == 1) return FALSE;
    if (RegStr(hs, L"ParentKeyName", tmp, 256)) return FALSE;
    if (RegStr(hs, L"ReleaseType", tmp, 256) &&
        (StrStrIW(tmp, L"Update") || StrStrIW(tmp, L"Hotfix"))) return FALSE;

    RegStr(hs, L"DisplayVersion", a->version, 64);
    RegStr(hs, L"Publisher", a->publisher, 128);
    RegStr(hs, L"UninstallString", a->uninst, 1024);
    RegStr(hs, L"QuietUninstallString", a->quiet, 1024);
    RegDw(hs, L"WindowsInstaller", &msi);
    RegStr(hs, L"DisplayIcon", a->icon, MAX_PATH + 16);

    if (!a->uninst[0] && msi == 1 && sub[0] == L'{')
        wnsprintfW(a->uninst, 1024, L"MsiExec.exe /X%s", sub);
    if (!a->uninst[0]) return FALSE;

    sl = wcslen(sub);
    a->inno = sl > 4 && !lstrcmpiW(sub + sl - 4, L"_is1");
    BuildCmd(a);
    return TRUE;
}

typedef BOOL (*EntryFn)(const App *a, void *ctx);

static BOOL ScanKey(HKEY root, REGSAM view, EntryFn fn, void *ctx)
{
    HKEY hk;
    BOOL stop = FALSE;
    if (RegOpenKeyExW(root, UNINST_KEY, 0, KEY_READ | view, &hk) != ERROR_SUCCESS)
        return FALSE;
    for (DWORD i = 0; !stop; i++) {
        WCHAR sub[256];
        DWORD n = 256;
        HKEY hs;
        App a;
        LONG r = RegEnumKeyExW(hk, i, sub, &n, NULL, NULL, NULL, NULL);
        if (r == ERROR_MORE_DATA) continue;
        if (r != ERROR_SUCCESS) break;
        if (RegOpenKeyExW(hk, sub, 0, KEY_READ | view, &hs) != ERROR_SUCCESS) continue;
        BOOL ok = ReadEntry(hs, sub, &a);
        RegCloseKey(hs);
        if (ok) stop = fn(&a, ctx);
    }
    RegCloseKey(hk);
    return stop;
}

static BOOL ScanAll(EntryFn fn, void *ctx)
{
    return ScanKey(HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY, fn, ctx) ||
           ScanKey(HKEY_LOCAL_MACHINE, KEY_WOW64_32KEY, fn, ctx) ||
           ScanKey(HKEY_CURRENT_USER, 0, fn, ctx);
}

static BOOL AddApp(const App *a, void *ctx)
{
    (void)ctx;
    for (int k = 0; k < g_appCount; k++)
        if (!lstrcmpiW(g_apps[k].name, a->name) && !lstrcmpiW(g_apps[k].version, a->version) &&
            !lstrcmpiW(g_apps[k].uninst, a->uninst))
            return FALSE;
    if (g_appCount == g_appCap) {
        int cap = g_appCap ? g_appCap * 2 : 256;
        App *p = (App *)realloc(g_apps, (size_t)cap * sizeof(App));
        if (!p) return TRUE;
        g_apps = p;
        g_appCap = cap;
    }
    g_apps[g_appCount++] = *a;
    return FALSE;
}

typedef struct { const WCHAR *name; } FindCtx;
static BOOL MatchName(const App *a, void *ctx)
{
    return !lstrcmpiW(a->name, ((FindCtx *)ctx)->name);
}

static BOOL StillInstalled(const WCHAR *name)
{
    FindCtx c = { name };
    return ScanAll(MatchName, &c);
}

static void LoadApps(void)
{
    g_appCount = 0;
    ScanAll(AddApp, NULL);
    BuildAppImages();
    for (int p = 0; p < PKG_COUNT; p++) {
        g_pkgs[p].installed = FALSE;
        for (int i = 0; i < g_appCount; i++)
            if (StrStrIW(g_apps[i].name, g_pkgs[p].match)) { g_pkgs[p].installed = TRUE; break; }
    }
}

/* ------------------------------------------------------------------ */
/* Listes                                                              */
/* ------------------------------------------------------------------ */

static int CALLBACK CompareApps(LPARAM l1, LPARAM l2, LPARAM sort)
{
    const App *a = &g_apps[l1], *b = &g_apps[l2];
    int col = (int)(sort & 0xFF), r = 0;
    switch (col) {
    case 1: r = StrCmpLogicalW(a->version, b->version); break;
    case 2: r = lstrcmpiW(a->publisher, b->publisher); break;
    case 3: r = (b->silent > a->silent) - (b->silent < a->silent); break;
    case 4: r = b->state - a->state; break;
    default: break;
    }
    if (r == 0) r = lstrcmpiW(a->name, b->name);
    return (sort & 0x100) ? -r : r;
}

static void SetStatus(const WCHAR *text)
{
    lstrcpynW(g_status, text, 256);
    InvalidateRect(g_hMain, &g_rcFooter, FALSE);
}

static int CountChecked(void)
{
    int n = 0;
    for (int i = 0; i < g_appCount; i++) if (g_apps[i].checked) n++;
    return n;
}

static int CountPkgs(void)
{
    int n = 0;
    for (int i = 0; i < PKG_COUNT; i++) if (ListView_GetCheckState(g_hPkgs, i)) n++;
    return n;
}

static void UpdateLabels(void)
{
    g_sec[0].count = CountChecked();
    g_sec[1].count = CountPkgs();
    SetWindowTextW(g_hGo, g_busy ? L"En cours…" : L"GO");
    EnableWindow(g_hGo, !g_busy);
    EnableWindow(g_hRefresh, !g_busy);
    EnableWindow(g_hCheckUpd, !g_busy && !g_checking);
    EnableWindow(g_hApps, !g_busy);
    EnableWindow(g_hPkgs, !g_busy);
    EnableWindow(g_hWU, !g_busy);
    InvalidateRect(g_hMain, NULL, FALSE);
}

static const WCHAR *AppStateText(int s)
{
    switch (s) {
    case AS_WAIT:  return L"En attente…";
    case AS_RUN:   return L"Désinstallation…";
    case AS_OK:    return L"Désinstallé";
    case AS_STILL: return L"Toujours présent";
    case AS_FAIL:  return L"Échec du lancement";
    default:       return L"";
    }
}

static void SetAppRow(int appIdx)
{
    LVFINDINFOW fi;
    ZeroMemory(&fi, sizeof(fi));
    fi.flags = LVFI_PARAM;
    fi.lParam = appIdx;
    int row = ListView_FindItem(g_hApps, -1, &fi);
    if (row >= 0)
        ListView_SetItemText(g_hApps, row, 4, (LPWSTR)AppStateText(g_apps[appIdx].state));
}

static void PopulateApps(void)
{
    WCHAR filter[128];
    GetWindowTextW(g_hSearch, filter, 128);
    StrTrimW(filter, L" \t");

    g_populating = TRUE;
    SendMessageW(g_hApps, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(g_hApps);

    int shown = 0;
    for (int i = 0; i < g_appCount; i++) {
        App *a = &g_apps[i];
        if (filter[0] && !a->checked && !StrStrIW(a->name, filter) && !StrStrIW(a->publisher, filter))
            continue;
        LVITEMW it;
        ZeroMemory(&it, sizeof(it));
        it.mask = LVIF_TEXT | LVIF_PARAM | LVIF_IMAGE;
        it.iItem = shown;
        it.pszText = a->name;
        it.iImage = a->img;
        it.lParam = i;
        int row = ListView_InsertItem(g_hApps, &it);
        if (row < 0) continue;
        ListView_SetItemText(g_hApps, row, 1, a->version);
        ListView_SetItemText(g_hApps, row, 2, a->publisher);
        ListView_SetItemText(g_hApps, row, 3, (LPWSTR)(a->silent ? L"Silencieux" : L"Avec fenêtre"));
        ListView_SetItemText(g_hApps, row, 4, (LPWSTR)AppStateText(a->state));
        ListView_SetCheckState(g_hApps, row, a->checked);
        shown++;
    }
    ListView_SortItems(g_hApps, CompareApps, (LPARAM)(g_sortCol | (g_sortDesc ? 0x100 : 0)));
    SendMessageW(g_hApps, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_hApps, NULL, TRUE);
    g_populating = FALSE;

    if (!g_busy) {
        WCHAR st[128];
        if (shown == g_appCount)
            wnsprintfW(st, 128, L"%d logiciels installés", g_appCount);
        else
            wnsprintfW(st, 128, L"%d logiciels affichés sur %d", shown, g_appCount);
        SetStatus(st);
    }
    UpdateLabels();
}

static void RefreshPkgs(void)
{
    WCHAR buf[200];
    for (int i = 0; i < PKG_COUNT; i++) {
        Pkg *p = &g_pkgs[i];
        switch (p->state) {
        case PS_WAITING:  lstrcpynW(buf, L"En attente…", 200); break;
        case PS_DOWNLOAD: lstrcpynW(buf, L"Téléchargement…", 200); break;
        case PS_RUNNING:  lstrcpynW(buf, L"Installation…", 200); break;
        case PS_OK:       lstrcpynW(buf, L"Installé ✔", 200); break;
        case PS_FAILED:   wnsprintfW(buf, 200, L"Échec : %s", p->err); break;
        default:          lstrcpynW(buf, p->installed ? L"Déjà installé" : L"Non installé", 200); break;
        }
        ListView_SetItemText(g_hPkgs, i, 1, buf);
    }
}

static void RefreshAll(void)
{
    HCURSOR old = SetCursor(LoadCursorW(NULL, IDC_WAIT));
    LoadApps();
    PopulateApps();
    BuildPkgImages();
    RefreshPkgs();
    SetCursor(old);
}

/* ------------------------------------------------------------------ */
/* Exécution                                                           */
/* ------------------------------------------------------------------ */

static void PostStatusF(const WCHAR *fmt, const WCHAR *name, int i, int n)
{
    WCHAR *s = (WCHAR *)malloc(512 * sizeof(WCHAR));
    if (!s) return;
    wnsprintfW(s, 512, fmt, name, i, n);
    if (!PostMessageW(g_hMain, WM_STATUS, 0, (LPARAM)s))
        free(s);
}

static BOOL Spawn(const WCHAR *cmd, HANDLE job, PROCESS_INFORMATION *pi)
{
    STARTUPINFOW si;
    size_t len = wcslen(cmd) + 1;
    WCHAR *buf = (WCHAR *)malloc(len * sizeof(WCHAR));   /* CreateProcessW modifie la ligne */
    if (!buf) return FALSE;
    memcpy(buf, cmd, len * sizeof(WCHAR));
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    BOOL ok = CreateProcessW(NULL, buf, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &si, pi);
    free(buf);
    if (!ok) return FALSE;
    if (job) AssignProcessToJobObject(job, pi->hProcess);
    ResumeThread(pi->hThread);
    return TRUE;
}

/*
 * Lance une commande et attend sa fin, ainsi que celle des processus qu'elle
 * a lancés (beaucoup de désinstalleurs se relancent depuis %TEMP%).
 */
static BOOL RunWaitEx(const WCHAR *cmd, DWORD *exitCode, BOOL waitChildren)
{
    PROCESS_INFORMATION pi;
    HANDLE job = CreateJobObjectW(NULL, NULL);
    BOOL ok = Spawn(cmd, job, &pi);

    if (!ok) {
        WCHAR comspec[MAX_PATH];
        if (!GetEnvironmentVariableW(L"ComSpec", comspec, MAX_PATH))
            lstrcpynW(comspec, L"cmd.exe", MAX_PATH);
        size_t len = wcslen(cmd) + MAX_PATH + 16;
        WCHAR *full = (WCHAR *)malloc(len * sizeof(WCHAR));
        if (full) {
            wnsprintfW(full, (int)len, L"\"%s\" /c \"%s\"", comspec, cmd);
            ok = Spawn(full, job, &pi);
            free(full);
        }
    }
    if (!ok) {
        if (job) CloseHandle(job);
        return FALSE;
    }

    DWORD start = GetTickCount();
    WaitForSingleObject(pi.hProcess, STEP_TIMEOUT);
    if (exitCode && !GetExitCodeProcess(pi.hProcess, exitCode)) *exitCode = (DWORD)-1;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    if (job && waitChildren) {
        for (;;) {
            JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info;
            if (!QueryInformationJobObject(job, JobObjectBasicAccountingInformation, &info, sizeof(info), NULL))
                break;
            if (info.ActiveProcesses == 0) break;
            if (GetTickCount() - start > STEP_TIMEOUT) break;
            Sleep(500);
        }
    }
    if (job) CloseHandle(job);
    return TRUE;
}

static BOOL RunWait(const WCHAR *cmd, DWORD *exitCode)
{
    return RunWaitEx(cmd, exitCode, TRUE);
}

static BOOL IsSuccess(DWORD c) { return c == 0 || c == 3010 || c == 1641; }

/* ---- téléchargement -------------------------------------------------- */

static WCHAR g_tmpDir[MAX_PATH];

#define DL_USER_AGENT L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0 Safari/537.36"

/* Télécharge url dans dst sans passer par le cache de Windows (toujours la version actuelle du serveur).
   finalUrl (facultatif) reçoit l'adresse réelle après redirections. */
static BOOL DownloadEx(const WCHAR *url, const WCHAR *dst, WCHAR *finalUrl, int cch)
{
    HINTERNET net, req;
    HANDLE f;
    DWORD status = 0, len = sizeof(status), timeout = 60000;
    BOOL ok = FALSE;
    BYTE *buf;

    if (finalUrl && cch > 0) finalUrl[0] = 0;
    DeleteFileW(dst);
    net = InternetOpenW(DL_USER_AGENT, INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (!net) return FALSE;
    InternetSetOptionW(net, INTERNET_OPTION_CONNECT_TIMEOUT, &timeout, sizeof(timeout));
    InternetSetOptionW(net, INTERNET_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof(timeout));
    req = InternetOpenUrlW(net, url, L"Accept: */*\r\nCache-Control: no-cache\r\n", (DWORD)-1,
                           INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_PRAGMA_NOCACHE |
                           INTERNET_FLAG_NO_UI | INTERNET_FLAG_NO_COOKIES, 0);
    if (!req) { InternetCloseHandle(net); return FALSE; }
    if (HttpQueryInfoW(req, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status, &len, NULL) && status != 200) {
        InternetCloseHandle(req);
        InternetCloseHandle(net);
        return FALSE;
    }
    if (finalUrl && cch > 0) {
        DWORD l = (DWORD)cch * sizeof(WCHAR);
        if (!InternetQueryOptionW(req, INTERNET_OPTION_URL, finalUrl, &l)) lstrcpynW(finalUrl, url, cch);
    }
    buf = (BYTE *)malloc(65536);
    f = CreateFileW(dst, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (buf && f != INVALID_HANDLE_VALUE) {
        ok = TRUE;
        for (;;) {
            DWORD rd = 0, wr = 0;
            if (!InternetReadFile(req, buf, 65536, &rd)) { ok = FALSE; break; }
            if (rd == 0) break;
            if (!WriteFile(f, buf, rd, &wr, NULL) || wr != rd) { ok = FALSE; break; }
        }
    }
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    free(buf);
    InternetCloseHandle(req);
    InternetCloseHandle(net);
    if (!ok) DeleteFileW(dst);
    return ok;
}

static BOOL Download(const WCHAR *url, const WCHAR *dst)
{
    return DownloadEx(url, dst, NULL, 0);
}

static char *FetchText(const WCHAR *url)
{
    WCHAR path[MAX_PATH];
    char *buf = NULL;
    static volatile LONG counter = 0;
    CreateDirectoryW(g_tmpDir, NULL);
    wnsprintfW(path, MAX_PATH, L"%s\\page%u_%ld.tmp", g_tmpDir, (unsigned)GetCurrentThreadId(),
               (long)InterlockedIncrement(&counter));
    if (!Download(url, path)) return NULL;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD size = GetFileSize(h, NULL), rd = 0;
        if (size != INVALID_FILE_SIZE && size < 8 * 1024 * 1024) {
            buf = (char *)malloc(size + 1);
            if (buf && ReadFile(h, buf, size, &rd, NULL)) buf[rd] = 0;
            else { free(buf); buf = NULL; }
        }
        CloseHandle(h);
    }
    DeleteFileW(path);
    return buf;
}

/* Cherche prefix + [0-9.]+ + suffix dans txt ; écrit le jeton complet dans out */
static BOOL FindToken(const char *txt, const char *prefix, const char *suffix, char *out, int cap)
{
    size_t pl = strlen(prefix), sl = strlen(suffix);
    for (const char *p = strstr(txt, prefix); p; p = strstr(p + 1, prefix)) {
        const char *d = p + pl, *e = d;
        while ((*e >= '0' && *e <= '9') || *e == '.') e++;
        if (e == d || strncmp(e, suffix, sl) != 0) continue;
        int len = (int)(e + sl - p);
        if (len >= cap) continue;
        memcpy(out, p, (size_t)len);
        out[len] = 0;
        return TRUE;
    }
    return FALSE;
}

/* Valeur texte d'une clé JSON (première occurrence) : "key": "valeur" */
static BOOL JsonStr(const char *txt, const char *start, const char *key, char *out, int cap)
{
    char pat[64];
    wnsprintfA(pat, 64, "\"%s\"", key);
    for (const char *p = strstr(start ? start : txt, pat); p; p = strstr(p + 1, pat)) {
        const char *v = p + strlen(pat);
        while (*v == ' ' || *v == '\t' || *v == '\r' || *v == '\n') v++;
        if (*v != ':') continue;
        v++;
        while (*v == ' ' || *v == '\t' || *v == '\r' || *v == '\n') v++;
        if (*v != '"') continue;
        v++;
        int n = 0;
        while (v[n] && v[n] != '"' && n < cap - 1) n++;
        if (v[n] != '"') continue;
        memcpy(out, v, (size_t)n);
        out[n] = 0;
        return TRUE;
    }
    return FALSE;
}

static BOOL EndsWithI(const char *s, const char *suffix)
{
    size_t a = strlen(s), b = strlen(suffix);
    return a >= b && lstrcmpiA(s + a - b, suffix) == 0;
}

/* Premier fichier d'une version GitHub (API releases) dont le nom finit par suffix */
static BOOL GithubAsset(const char *txt, const char *suffix, char *out, int cap)
{
    const char *p = txt;
    char url[1024];
    for (;;) {
        const char *k = strstr(p, "\"browser_download_url\"");
        if (!k) return FALSE;
        if (JsonStr(txt, k, "browser_download_url", url, sizeof(url)) && EndsWithI(url, suffix) &&
            !strncmp(url, "https://", 8)) {
            lstrcpynA(out, url, cap);
            return TRUE;
        }
        p = k + 1;
    }
}

/* Lit un entier à partir de *pp ; -1 s'il n'y a pas de chiffre */
static int ReadInt(const char **pp)
{
    const char *p = *pp;
    int v = 0, n = 0;
    while (*p >= '0' && *p <= '9' && n < 9) { v = v * 10 + (*p - '0'); p++; n++; }
    *pp = p;
    return n ? v : -1;
}

/* Compare deux numéros de version « v1.2.3 » / « 1.2.3.4 » */
static int CompareVersionW(const WCHAR *a, const WCHAR *b)
{
    for (int i = 0; i < 4; i++) {
        int x = 0, y = 0;
        while (*a && (*a < L'0' || *a > L'9')) a++;
        while (*b && (*b < L'0' || *b > L'9')) b++;
        while (*a >= L'0' && *a <= L'9') x = x * 10 + (*a++ - L'0');
        while (*b >= L'0' && *b <= L'9') y = y * 10 + (*b++ - L'0');
        if (x != y) return x < y ? -1 : 1;
    }
    return 0;
}

/* OpenVPN : le plus récent OpenVPN-a.b.c-Innn-amd64.msi de la liste */
static BOOL BestOpenVpn(const char *txt, char *out, int cap)
{
    int best[4] = { -1, -1, -1, -1 };
    BOOL found = FALSE;
    for (const char *p = strstr(txt, "OpenVPN-"); p; p = strstr(p + 1, "OpenVPN-")) {
        const char *c = p + 8;
        int v[4];
        v[0] = ReadInt(&c); if (v[0] < 0 || *c != '.') continue; c++;
        v[1] = ReadInt(&c); if (v[1] < 0 || *c != '.') continue; c++;
        v[2] = ReadInt(&c); if (v[2] < 0 || strncmp(c, "-I", 2) != 0) continue; c += 2;
        v[3] = ReadInt(&c); if (v[3] < 0 || strncmp(c, "-amd64.msi", 10) != 0) continue;
        c += 10;
        if (*c == '.') continue;   /* .msi.asc, .msi.sig… */
        int better = 0;
        for (int k = 0; k < 4 && !better; k++) {
            if (v[k] > best[k]) better = 1;
            else if (v[k] < best[k]) break;
        }
        if (better) {
            int len = (int)(c - p);
            if (len >= cap) continue;
            memcpy(best, v, sizeof(best));
            memcpy(out, p, (size_t)len);
            out[len] = 0;
            found = TRUE;
        }
    }
    return found;
}

/* Okular : versions « release-AA.MM/ » de la liste, triées de la plus récente à la plus ancienne */
static int OkularReleases(const char *txt, int rel[][2], int max)
{
    int n = 0;
    for (const char *p = strstr(txt, "release-"); p && n < max; p = strstr(p + 1, "release-")) {
        const char *c = p + 8;
        int a = ReadInt(&c);
        if (a < 0 || *c != '.') continue;
        c++;
        int b = ReadInt(&c);
        if (b < 0 || *c != '/') continue;
        int dup = 0;
        for (int k = 0; k < n; k++) if (rel[k][0] == a && rel[k][1] == b) dup = 1;
        if (dup) continue;
        rel[n][0] = a;
        rel[n][1] = b;
        n++;
    }
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++)
            if (rel[j][0] > rel[i][0] || (rel[j][0] == rel[i][0] && rel[j][1] > rel[i][1])) {
                int t0 = rel[i][0], t1 = rel[i][1];
                rel[i][0] = rel[j][0]; rel[i][1] = rel[j][1];
                rel[j][0] = t0; rel[j][1] = t1;
            }
    return n;
}

/* Okular : l'installeur .exe x86_64 de numéro de build le plus élevé */
static BOOL BestOkularExe(const char *txt, char *out, int cap)
{
    int best = -1;
    for (const char *p = strstr(txt, "okular-release_"); p; p = strstr(p + 1, "okular-release_")) {
        const char *c = p + 15;
        if (ReadInt(&c) < 0 || *c != '.') continue;
        c++;
        if (ReadInt(&c) < 0 || *c != '-') continue;
        c++;
        int build = ReadInt(&c);
        if (build < 0 || strncmp(c, "-windows-", 9) != 0) continue;
        const char *e = c;
        int lim = 0;
        while (*e && *e != '"' && *e != '\'' && *e != '<' && *e != ' ' && lim < 80) { e++; lim++; }
        int len = (int)(e - p);
        if (len < 12 || len >= cap) continue;
        if (strncmp(e - 10, "x86_64.exe", 10) != 0) continue;   /* exclut .exe.sha256, .7z… */
        if (build > best) {
            best = build;
            memcpy(out, p, (size_t)len);
            out[len] = 0;
        }
    }
    return best >= 0;
}

/* Premier lien https://… contenant « contains » et finissant par « suffix » */
static BOOL FindUrlWith(const char *txt, const char *prefix, const char *contains, const char *suffix,
                        char *out, int cap)
{
    for (const char *p = strstr(txt, prefix); p; p = strstr(p + 1, prefix)) {
        const char *e = p;
        while (*e && *e != '"' && *e != '\'' && *e != '<' && *e != ' ' && *e != ')' && e - p < 400) e++;
        int len = (int)(e - p);
        if (len >= cap) continue;
        char tmp[512];
        if (len >= (int)sizeof(tmp)) continue;
        memcpy(tmp, p, (size_t)len);
        tmp[len] = 0;
        if (contains && !strstr(tmp, contains)) continue;
        if (!EndsWithI(tmp, suffix)) continue;
        lstrcpynA(out, tmp, cap);
        return TRUE;
    }
    return FALSE;
}

static BOOL ResolveUrl(const Pkg *p, WCHAR *url, int cch, BOOL useFallback)
{
    char *txt, tok[512];
    BOOL ok = FALSE;

    switch (p->resolver) {
    case R_VLC:
        txt = FetchText(L"https://download.videolan.org/pub/videolan/vlc/last/win64/");
        if (txt && FindToken(txt, "vlc-", "-win64.exe", tok, sizeof(tok))) {
            wnsprintfW(url, cch, L"https://download.videolan.org/pub/videolan/vlc/last/win64/%hs", tok);
            ok = TRUE;
        }
        free(txt);
        break;

    case R_7ZIP:
        txt = FetchText(L"https://www.7-zip.org/download.html");
        if (txt && FindToken(txt, "a/7z", "-x64.exe", tok, sizeof(tok))) {
            wnsprintfW(url, cch, L"https://www.7-zip.org/%hs", tok);
            ok = TRUE;
        }
        free(txt);
        break;

    case R_ADOBE:
        txt = FetchText(L"https://rdc.adobe.io/reader/products?lang=fr&site=enterprise&os=Windows%2011"
                        L"&country=FR&nativeOs=Windows%2010&api_key=dc-get-adobereader-cdn");
        if (txt) {
            const char *v = strstr(txt, "\"version\"");
            if (v) {
                char digits[32];
                int n = 0;
                v += 9;
                while (*v == ' ' || *v == ':' || *v == '"') v++;
                while (((*v >= '0' && *v <= '9') || *v == '.') && n < 31) {
                    if (*v != '.') digits[n++] = *v;
                    v++;
                }
                digits[n] = 0;
                if (n >= 8) {
                    wnsprintfW(url, cch,
                               L"https://ardownload2.adobe.com/pub/adobe/acrobat/win/AcrobatDC/%hs/AcroRdrDCx64%hs_MUI.exe",
                               digits, digits);
                    ok = TRUE;
                }
            }
        }
        free(txt);
        break;

    case R_LIBRE: {
        /* dossier « stable » : on prend la version la plus récente (ex. 25.8.3/) */
        txt = FetchText(L"https://download.documentfoundation.org/libreoffice/stable/");
        if (txt) {
            int best[3] = { -1, -1, -1 };
            char bestStr[32] = "";
            for (const char *q = strstr(txt, "href=\""); q; q = strstr(q + 1, "href=\"")) {
                int v[3], n = 0;
                const char *c = q + 6;
                char tmp[32];
                int tl = 0;
                for (int part = 0; part < 3; part++) {
                    if (*c < '0' || *c > '9') { n = -1; break; }
                    v[part] = 0;
                    while (*c >= '0' && *c <= '9' && tl < 30) { v[part] = v[part] * 10 + (*c - '0'); tmp[tl++] = *c++; }
                    if (part < 2) { if (*c != '.') { n = -1; break; } tmp[tl++] = *c++; }
                    n++;
                }
                if (n != 3 || *c != '/') continue;
                tmp[tl] = 0;
                if (v[0] > best[0] || (v[0] == best[0] && (v[1] > best[1] || (v[1] == best[1] && v[2] > best[2])))) {
                    best[0] = v[0]; best[1] = v[1]; best[2] = v[2];
                    lstrcpynA(bestStr, tmp, 32);
                }
            }
            if (bestStr[0]) {
                wnsprintfW(url, cch,
                           L"https://download.documentfoundation.org/libreoffice/stable/%hs/win/x86_64/LibreOffice_%hs_Win_x86-64.msi",
                           bestStr, bestStr);
                ok = TRUE;
            }
        }
        free(txt);
        break;
    }

    case R_PAGE:
        /* lien cherché dans une page web (ex. page des liens directs d'Adobe) */
        txt = FetchText(p->page);
        if (txt && FindUrlWith(txt, p->pagePrefix, p->pageContains, p->pageSuffix, tok, sizeof(tok))) {
            MultiByteToWideChar(CP_UTF8, 0, tok, -1, url, cch);
            ok = TRUE;
        }
        free(txt);
        break;

    case R_OPENVPN:
        txt = FetchText(L"https://build.openvpn.net/downloads/releases/");
        if (txt && BestOpenVpn(txt, tok, sizeof(tok))) {
            wnsprintfW(url, cch, L"https://swupdate.openvpn.org/community/releases/%hs", tok);
            ok = TRUE;
        }
        free(txt);
        break;

    case R_OKULAR: {
        int rel[16][2];
        int n = 0;
        txt = FetchText(L"https://cdn.kde.org/ci-builds/graphics/okular/");
        if (txt) n = OkularReleases(txt, rel, 16);
        free(txt);
        for (int k = 0; k < n && k < 3 && !ok; k++) {
            WCHAR dir[256];
            wnsprintfW(dir, 256, L"https://cdn.kde.org/ci-builds/graphics/okular/release-%d.%02d/windows/",
                       rel[k][0], rel[k][1]);
            txt = FetchText(dir);
            if (txt && BestOkularExe(txt, tok, sizeof(tok))) {
                wnsprintfW(url, cch, L"%s%hs", dir, tok);
                ok = TRUE;
            }
            free(txt);
        }
        break;
    }

    case R_GITHUB: {
        WCHAR api[256];
        char big[1024];
        wnsprintfW(api, 256, L"https://api.github.com/repos/%s/releases/latest", p->ghRepo);
        txt = FetchText(api);
        if (txt && GithubAsset(txt, p->ghSuffix, big, sizeof(big))) {
            MultiByteToWideChar(CP_UTF8, 0, big, -1, url, cch);
            ok = TRUE;
        }
        free(txt);
        break;
    }

    default:
        break;
    }
    if (!ok && p->url && (p->resolver == R_FIXED || useFallback)) {
        lstrcpynW(url, p->url, cch);    /* lien direct, ou lien de secours en dernier recours */
        ok = TRUE;
    }
    return ok;
}

/* Signature Authenticode valide (exe ou msi) */
static BOOL VerifySignature(const WCHAR *file)
{
    WINTRUST_FILE_INFO fi;
    WINTRUST_DATA wd;
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    LONG r;

    ZeroMemory(&fi, sizeof(fi));
    fi.cbStruct = sizeof(fi);
    fi.pcwszFilePath = file;
    ZeroMemory(&wd, sizeof(wd));
    wd.cbStruct = sizeof(wd);
    wd.dwUIChoice = WTD_UI_NONE;
    wd.fdwRevocationChecks = WTD_REVOKE_NONE;
    wd.dwUnionChoice = WTD_CHOICE_FILE;
    wd.pFile = &fi;
    wd.dwStateAction = WTD_STATEACTION_VERIFY;
    r = WinVerifyTrust(NULL, &action, &wd);
    wd.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(NULL, &action, &wd);
    return r == ERROR_SUCCESS;
}

static BOOL FindWinget(WCHAR *out)
{
    WCHAR local[MAX_PATH], pf[MAX_PATH], pat[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    BOOL found = FALSE;

    if (SearchPathW(NULL, L"winget.exe", NULL, MAX_PATH, out, NULL))
        return TRUE;
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH)) {
        wnsprintfW(out, MAX_PATH, L"%s\\Microsoft\\WindowsApps\\winget.exe", local);
        if (GetFileAttributesW(out) != INVALID_FILE_ATTRIBUTES)
            return TRUE;
    }
    if (!GetEnvironmentVariableW(L"ProgramW6432", pf, MAX_PATH) &&
        !GetEnvironmentVariableW(L"ProgramFiles", pf, MAX_PATH))
        return FALSE;
    wnsprintfW(pat, MAX_PATH, L"%s\\WindowsApps\\Microsoft.DesktopAppInstaller_*_x64__8wekyb3d8bbwe", pf);
    h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    do {
        WCHAR cand[MAX_PATH];
        wnsprintfW(cand, MAX_PATH, L"%s\\WindowsApps\\%s\\winget.exe", pf, fd.cFileName);
        if (GetFileAttributesW(cand) != INVALID_FILE_ATTRIBUTES) {
            lstrcpynW(out, cand, MAX_PATH);   /* garde la dernière version listée */
            found = TRUE;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return found;
}

/* Cherche le programme d'installation dans le dossier extrait (racine ou un sous-dossier) */
static BOOL FindSetupExe(const WCHAR *dir, const WCHAR *exe, WCHAR *out)
{
    WCHAR pat[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    wnsprintfW(out, MAX_PATH, L"%s\\%s", dir, exe);
    if (GetFileAttributesW(out) != INVALID_FILE_ATTRIBUTES) return TRUE;
    wnsprintfW(pat, MAX_PATH, L"%s\\*", dir);
    h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    BOOL found = FALSE;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && fd.cFileName[0] != L'.') {
            wnsprintfW(out, MAX_PATH, L"%s\\%s\\%s", dir, fd.cFileName, exe);
            if (GetFileAttributesW(out) != INVALID_FILE_ATTRIBUTES) found = TRUE;
        }
    } while (!found && FindNextFileW(h, &fd));
    FindClose(h);
    return found;
}

static BOOL InstallZip(int i, Pkg *p, const WCHAR *zip)
{
    WCHAR dir[MAX_PATH], tar[MAX_PATH], cmd[2048], setup[MAX_PATH], sys[MAX_PATH];
    DWORD code = 0;

    wnsprintfW(dir, MAX_PATH, L"%s\\cc%d", g_tmpDir, i);
    CreateDirectoryW(dir, NULL);
    if (!GetSystemDirectoryW(sys, MAX_PATH)) lstrcpynW(sys, L"C:\\Windows\\System32", MAX_PATH);
    wnsprintfW(tar, MAX_PATH, L"%s\\tar.exe", sys);
    wnsprintfW(cmd, 2048, L"\"%s\" -xf \"%s\" -C \"%s\"", tar, zip, dir);
    if (!RunWait(cmd, &code) || code != 0 || !FindSetupExe(dir, p->exeInZip, setup)) {
        lstrcpynW(p->err, L"impossible d'extraire l'installeur", 160);
        return FALSE;
    }
    if (!VerifySignature(setup)) {
        lstrcpynW(p->err, L"signature du fichier invalide", 160);
        return FALSE;
    }
    PostMessageW(g_hMain, WM_PKG_STATE, (WPARAM)i, PS_RUNNING);
    wnsprintfW(cmd, 2048, L"\"%s\" %s", setup, p->args);
    /* certains installeurs (Creative Cloud) laissent des services tourner */
    BOOL ok = RunWaitEx(cmd, &code, p->waitChildren) && IsSuccess(code);
    if (!ok) wnsprintfW(p->err, 160, L"l'installeur a renvoyé le code %u", (unsigned)code);
    return ok;
}

/* Nom du fichier à la fin d'une adresse (sans paramètres, %20 -> espace) */
static void UrlFileName(const WCHAR *url, WCHAR *out, int cch)
{
    WCHAR tmp[1024], *q;
    int n = 0;
    lstrcpynW(tmp, url, 1024);
    q = wcschr(tmp, L'?');
    if (q) *q = 0;
    q = wcsrchr(tmp, L'/');
    q = q ? q + 1 : tmp;
    for (; *q && n < cch - 1; q++) {
        if (q[0] == L'%' && q[1] == L'2' && q[2] == L'0') { out[n++] = L' '; q += 2; }
        else out[n++] = *q;
    }
    out[n] = 0;
}

static BOOL InstallDirect(int i, Pkg *p, BOOL useFallback)
{
    WCHAR url[1024], file[MAX_PATH], cmd[2048], real[2048], name[160];
    DWORD code = 0;

    PostMessageW(g_hMain, WM_PKG_STATE, (WPARAM)i, PS_DOWNLOAD);
    if (!ResolveUrl(p, url, 1024, useFallback)) {
        lstrcpynW(p->err, L"dernière version introuvable chez l'éditeur", 160);
        return FALSE;
    }
    wnsprintfW(file, MAX_PATH, L"%s\\setup%d.%s", g_tmpDir, i,
               p->type == T_ZIP ? L"zip" : p->type == T_MSI ? L"msi" : p->type == T_MSIX ? L"msixbundle" : L"exe");
    if (!DownloadEx(url, file, real, 2048)) {
        lstrcpynW(p->err, L"téléchargement impossible", 160);
        return FALSE;
    }
    UrlFileName(real[0] ? real : url, name, 160);
    if (useFallback)
        wnsprintfW(p->info, 200, L"%s (lien de secours : peut-être pas la dernière version)", name);
    else
        lstrcpynW(p->info, name, 200);
    if (p->type == T_ZIP) {
        BOOL okz = InstallZip(i, p, file);
        DeleteFileW(file);
        return okz;
    }
    if (!VerifySignature(file)) {
        lstrcpynW(p->err, L"signature du fichier invalide", 160);
        DeleteFileW(file);
        return FALSE;
    }

    PostMessageW(g_hMain, WM_PKG_STATE, (WPARAM)i, PS_RUNNING);
    if (p->type == T_MSI)
        wnsprintfW(cmd, 2048, L"msiexec.exe /i \"%s\" /qn /norestart", file);
    else if (p->type == T_MSIX) {
        /* paquet Store : installé pour tous les utilisateurs (apparaît à leur prochaine ouverture de session) */
        WCHAR sys[MAX_PATH];
        if (!GetSystemDirectoryW(sys, MAX_PATH)) lstrcpynW(sys, L"C:\\Windows\\System32", MAX_PATH);
        wnsprintfW(cmd, 2048, L"\"%s\\Dism.exe\" /Online /Add-ProvisionedAppxPackage /PackagePath:\"%s\" /SkipLicense /Quiet /NoRestart",
                   sys, file);
    }
    else
        wnsprintfW(cmd, 2048, L"\"%s\" %s", file, p->args);

    BOOL ok = RunWait(cmd, &code) && IsSuccess(code);
    if (!ok) wnsprintfW(p->err, 160, L"l'installeur a renvoyé le code %u", (unsigned)code);
    DeleteFileW(file);
    return ok;
}

static BOOL InstallWinget(int i, Pkg *p)
{
    WCHAR winget[MAX_PATH], cmd[1024];
    DWORD code = 0;
    if (!p->wingetId || !FindWinget(winget)) return FALSE;
    PostMessageW(g_hMain, WM_PKG_STATE, (WPARAM)i, PS_RUNNING);
    wnsprintfW(cmd, 1024,
               L"\"%s\" install --exact --id %s --source winget --silent --scope machine "
               L"--accept-package-agreements --accept-source-agreements",
               winget, p->wingetId);
    if (!RunWait(cmd, &code)) return FALSE;
    if (code == 0) lstrcpynW(p->info, L"dernière version via winget", 200);
    else if (code == WINGET_ALREADY_INSTALLED) lstrcpynW(p->info, L"déjà à jour (winget)", 200);
    return code == 0 || code == WINGET_ALREADY_INSTALLED;
}

/* ---- fichiers ------------------------------------------------------- */

static BOOL WriteFileAll(const WCHAR *path, const BYTE *data, DWORD size)
{
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD wr = 0;
    BOOL ok;
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    ok = WriteFile(h, data, size, &wr, NULL) && wr == size;
    CloseHandle(h);
    return ok;
}

static BOOL FileStartsWithMZ(const WCHAR *path)
{
    BYTE b[2] = { 0, 0 };
    DWORD rd = 0;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    ReadFile(h, b, 2, &rd, NULL);
    CloseHandle(h);
    return rd == 2 && b[0] == 'M' && b[1] == 'Z';
}

static void LaunchWindowsUpdate(void)
{
    const WCHAR *uri = L"ms-settings:windowsupdate-action";
    if ((INT_PTR)ShellExecuteW(g_hMain, L"open", uri, NULL, NULL, SW_SHOWNORMAL) <= 32) {
        WCHAR cmd[128];
        STARTUPINFOW si;
        PROCESS_INFORMATION pi;
        wnsprintfW(cmd, 128, L"explorer.exe %s", uri);
        ZeroMemory(&si, sizeof(si));
        si.cb = sizeof(si);
        if (CreateProcessW(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
}

/* ---- Firefox : uBlock Origin installé automatiquement (stratégie d'entreprise) ---- */

#define UBLOCK_ID L"uBlock0@raymondhill.net"

static BOOL FirefoxDir(WCHAR *dir)
{
    HKEY hk;
    WCHAR exe[MAX_PATH] = L"";
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\firefox.exe",
                      0, KEY_READ | KEY_WOW64_64KEY, &hk) == ERROR_SUCCESS) {
        RegStr(hk, NULL, exe, MAX_PATH);
        RegCloseKey(hk);
    }
    StrTrimW(exe, L"\"");
    if (exe[0] && GetFileAttributesW(exe) != INVALID_FILE_ATTRIBUTES) {
        lstrcpynW(dir, exe, MAX_PATH);
        PathRemoveFileSpecW(dir);
        return TRUE;
    }
    WCHAR pf[MAX_PATH];
    if (!GetEnvironmentVariableW(L"ProgramW6432", pf, MAX_PATH) &&
        !GetEnvironmentVariableW(L"ProgramFiles", pf, MAX_PATH))
        return FALSE;
    wnsprintfW(dir, MAX_PATH, L"%s\\Mozilla Firefox", pf);
    wnsprintfW(exe, MAX_PATH, L"%s\\firefox.exe", dir);
    return GetFileAttributesW(exe) != INVALID_FILE_ATTRIBUTES;
}

/*
 * Écrit distribution\policies.json : Firefox installe uBlock Origin depuis
 * addons.mozilla.org au prochain démarrage (l'utilisateur peut le désactiver).
 * Un policies.json existant n'est jamais écrasé.
 */
static BOOL AddUblockPolicy(WCHAR *msg, int cch)
{
    static const char json[] =
        "{\r\n"
        "  \"policies\": {\r\n"
        "    \"ExtensionSettings\": {\r\n"
        "      \"uBlock0@raymondhill.net\": {\r\n"
        "        \"installation_mode\": \"normal_installed\",\r\n"
        "        \"install_url\": \"https://addons.mozilla.org/firefox/downloads/latest/uBlock0@raymondhill.net/latest.xpi\"\r\n"
        "      }\r\n"
        "    }\r\n"
        "  }\r\n"
        "}\r\n";
    WCHAR dir[MAX_PATH], dist[MAX_PATH], file[MAX_PATH];

    if (!FirefoxDir(dir)) {
        lstrcpynW(msg, L"uBlock Origin non ajouté : dossier de Firefox introuvable", cch);
        return FALSE;
    }
    wnsprintfW(dist, MAX_PATH, L"%s\\distribution", dir);
    wnsprintfW(file, MAX_PATH, L"%s\\policies.json", dist);
    CreateDirectoryW(dist, NULL);

    if (GetFileAttributesW(file) != INVALID_FILE_ATTRIBUTES) {
        BOOL has = FALSE;
        HANDLE h = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD size = GetFileSize(h, NULL), rd = 0;
            if (size != INVALID_FILE_SIZE && size < 1024 * 1024) {
                char *buf = (char *)malloc(size + 1);
                if (buf && ReadFile(h, buf, size, &rd, NULL)) {
                    buf[rd] = 0;
                    has = strstr(buf, "uBlock0@raymondhill.net") != NULL;
                }
                free(buf);
            }
            CloseHandle(h);
        }
        if (has) {
            lstrcpynW(msg, L"uBlock Origin déjà prévu", cch);
            return TRUE;
        }
        lstrcpynW(msg, L"uBlock Origin non ajouté : un policies.json existe déjà, il n'a pas été modifié", cch);
        return FALSE;
    }
    if (!WriteFileAll(file, (const BYTE *)json, (DWORD)(sizeof(json) - 1))) {
        wnsprintfW(msg, cch, L"uBlock Origin non ajouté : écriture impossible (erreur %u)", (unsigned)GetLastError());
        return FALSE;
    }
    lstrcpynW(msg, L"avec uBlock Origin (ajouté au prochain démarrage de Firefox)", cch);
    return TRUE;
}

/* ---- mise à jour automatique depuis GitHub ---------------------------- */

static WCHAR g_updPath[MAX_PATH];     /* nouvel exe téléchargé, prêt à remplacer celui-ci */
static WCHAR g_updVersion[32];
static BOOL  g_updPending = FALSE;

static void SelfPath(WCHAR *self, WCHAR *old)
{
    GetModuleFileNameW(NULL, self, MAX_PATH);
    if (old) wnsprintfW(old, MAX_PATH, L"%s.old", self);
}

/* Remplace l'exe en cours par la nouvelle version ; relance si restart. */
static BOOL SwapExecutable(BOOL restart)
{
    WCHAR self[MAX_PATH], old[MAX_PATH], cmd[MAX_PATH + 32];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;

    if (!g_updPath[0]) return FALSE;
    SelfPath(self, old);
    DeleteFileW(old);
    if (!MoveFileExW(self, old, MOVEFILE_REPLACE_EXISTING)) return FALSE;    /* un exe lancé peut être renommé */
    if (!MoveFileExW(g_updPath, self, MOVEFILE_REPLACE_EXISTING)) {
        MoveFileExW(old, self, MOVEFILE_REPLACE_EXISTING);
        return FALSE;
    }
    g_updPath[0] = 0;
    if (!restart) return TRUE;

    wnsprintfW(cmd, MAX_PATH + 32, L"\"%s\" --updated", self);
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
        return TRUE;   /* fichier remplacé : la nouvelle version servira au prochain lancement */
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return TRUE;
}

/* Cherche une version plus récente de l'exe sur GitHub et la télécharge.
   0 : déjà à jour ; 1 : nouvelle version prête (g_updPath) ; -1 : aucune version lisible ; -2 : téléchargement raté */
static int FetchExeUpdate(WCHAR *tagOut, int tagCch)
{
    char *txt, tag[64], url[1024];
    WCHAR wtag[64], wurl[1024], self[MAX_PATH], dst[MAX_PATH];

    tagOut[0] = 0;
    txt = FetchText(L"https://api.github.com/repos/" UPDATE_REPO L"/releases/latest");
    if (!txt) return -1;
    if (!JsonStr(txt, NULL, "tag_name", tag, sizeof(tag)) || !GithubAsset(txt, ".exe", url, sizeof(url))) {
        free(txt);
        return -1;
    }
    free(txt);
    MultiByteToWideChar(CP_UTF8, 0, tag, -1, wtag, 64);
    lstrcpynW(tagOut, wtag, tagCch);
    if (CompareVersionW(wtag, APP_VERSION) <= 0) return 0;          /* déjà à jour */
    if (g_updPath[0] && !lstrcmpW(g_updVersion, wtag)) return 1;   /* déjà téléchargée */

    MultiByteToWideChar(CP_UTF8, 0, url, -1, wurl, 1024);
    SelfPath(self, NULL);
    wnsprintfW(dst, MAX_PATH, L"%s.update", self);                  /* même dossier : remplacement instantané */
    if (!Download(wurl, dst) || !FileStartsWithMZ(dst)) {
        DeleteFileW(dst);
        return -2;
    }
    {
        WIN32_FILE_ATTRIBUTE_DATA fa;
        if (!GetFileAttributesExW(dst, GetFileExInfoStandard, &fa) || (fa.nFileSizeHigh == 0 && fa.nFileSizeLow < 50 * 1024)) {
            DeleteFileW(dst);
            return -2;
        }
    }
    lstrcpynW(g_updPath, dst, MAX_PATH);
    return 1;
}

static DWORD WINAPI UpdateThread(LPVOID param)
{
    (void)param;
    WCHAR tag[64];
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (FetchExeUpdate(tag, 64) == 1) {
        WCHAR *v = _wcsdup(tag);
        if (v && !PostMessageW(g_hMain, WM_UPDATE_READY, 0, (LPARAM)v)) free(v);
    }
    CoUninitialize();
    return 0;
}

static void StartUpdateCheck(void)
{
    HANDLE h = CreateThread(NULL, 0, UpdateThread, NULL, 0, NULL);
    if (h) CloseHandle(h);
}

static DWORD WINAPI CleanupOldThread(LPVOID param)
{
    (void)param;
    WCHAR self[MAX_PATH], old[MAX_PATH];
    SelfPath(self, old);
    for (int i = 0; i < 40 && GetFileAttributesW(old) != INVALID_FILE_ATTRIBUTES; i++) {
        if (DeleteFileW(old)) break;
        Sleep(250);     /* l'ancienne version est peut-être encore en train de se fermer */
    }
    return 0;
}

static void AddLine(WCHAR *sum, const WCHAR *mark, const WCHAR *name, const WCHAR *detail)
{
    WCHAR line[512];
    wnsprintfW(line, 512, L"  %s  %s%s%s\n", mark, name, detail[0] ? L" — " : L"", detail);
    StrCatBuffW(sum, line, 8192);
}

static DWORD WINAPI GoThread(LPVOID param)
{
    GoJob *job = (GoJob *)param;
    int step = 0, total = job->nU + job->nI;
    int okU = 0, okI = 0;
    WCHAR *sum = (WCHAR *)calloc(8192, sizeof(WCHAR));

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    if (sum && job->nU) StrCatBuffW(sum, L"Désinstallation :\n", 8192);
    for (int k = 0; k < job->nU; k++) {
        UItem *u = &job->u[k];
        DWORD code = 0;
        int state;

        PostMessageW(g_hMain, WM_APP_STATE, (WPARAM)u->app, AS_RUN);
        PostStatusF(L"Désinstallation de %s… (%d/%d)", u->name, step + 1, total);

        if (!RunWait(u->cmd, &code))
            state = AS_FAIL;
        else
            state = StillInstalled(u->name) ? AS_STILL : AS_OK;
        if (state == AS_OK) okU++;

        if (sum) {
            WCHAR det[96] = L"";
            if (state == AS_STILL) wnsprintfW(det, 96, L"toujours présent (code %u)", (unsigned)code);
            if (state == AS_FAIL)  lstrcpynW(det, L"impossible de lancer le désinstalleur", 96);
            AddLine(sum, state == AS_OK ? L"✔" : L"✘", u->name, det);
        }
        PostMessageW(g_hMain, WM_APP_STATE, (WPARAM)u->app, state);
        PostMessageW(g_hMain, WM_PROGRESS, (WPARAM)++step, 0);
    }

    if (job->nI) {
        CreateDirectoryW(g_tmpDir, NULL);
        if (sum) StrCatBuffW(sum, job->nU ? L"\nInstallation :\n" : L"Installation :\n", 8192);
    }
    for (int k = 0; k < job->nI; k++) {
        int i = job->idx[k];
        Pkg *p = &g_pkgs[i];
        BOOL ok;

        p->err[0] = 0;
        PostStatusF(L"Installation de %s… (%d/%d)", p->name, step + 1, total);
        p->info[0] = 0;
        ok = InstallDirect(i, p, FALSE);                     /* dernière version chez l'éditeur */
        if (!ok) {
            WCHAR firstErr[160];
            lstrcpynW(firstErr, p->err, 160);
            if (InstallWinget(i, p)) ok = TRUE;              /* sinon winget (toujours à jour) */
            else if (p->url && p->resolver != R_FIXED) ok = InstallDirect(i, p, TRUE);   /* en dernier recours */
            if (!ok) lstrcpynW(p->err, firstErr, 160);
        }
        if (ok) { okI++; p->err[0] = 0; }

        {
            WCHAR extra[200] = L"";
            BOOL extraOk = TRUE;
            if (ok && p->ublock)
                extraOk = AddUblockPolicy(extra, 200);
            WCHAR detail[420];
            if (ok) {
                lstrcpynW(detail, p->info, 420);
                if (extra[0]) { if (detail[0]) StrCatBuffW(detail, L" ; ", 420); StrCatBuffW(detail, extra, 420); }
            }
            if (sum) AddLine(sum, ok ? (extraOk ? L"✔" : L"⚠") : L"✘", p->name, ok ? detail : p->err);
        }
        PostMessageW(g_hMain, WM_PKG_STATE, (WPARAM)i, ok ? PS_OK : PS_FAILED);
        PostMessageW(g_hMain, WM_PROGRESS, (WPARAM)++step, 0);
    }
    if (job->nI) RemoveDirectoryW(g_tmpDir);

    if (sum) {
        WCHAR head[200];
        if (job->nU || job->nI) {
            wnsprintfW(head, 200, L"\nRésultat : %d/%d désinstallé(s), %d/%d installé(s).",
                       okU, job->nU, okI, job->nI);
            StrCatBuffW(sum, head, 8192);
        }
        if (g_pendingWU)
            StrCatBuffW(sum, L"\n\nWindows Update a été lancé en parallèle : vérifiez sa fenêtre "
                             L"(un redémarrage peut être demandé).", 8192);
    }
    CoUninitialize();
    free(job->u);
    free(job);
    if (!PostMessageW(g_hMain, WM_JOB_DONE, 0, (LPARAM)sum))
        free(sum);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Action GO                                                           */
/* ------------------------------------------------------------------ */

static void StartJob(GoJob *job, BOOL wu)
{
    g_progMax = job->nU + job->nI;
    g_progPos = 0;
    g_pendingWU = wu;
    g_busy = TRUE;
    UpdateLabels();

    HANDLE h = CreateThread(NULL, 0, GoThread, job, 0, NULL);
    if (h) {
        CloseHandle(h);
        if (wu) {
            /* en parallèle, au premier plan : le launcher est encore la fenêtre active */
            LaunchWindowsUpdate();
        }
    } else {
        free(job->u);
        free(job);
        g_busy = FALSE;
        g_pendingWU = FALSE;
        UpdateLabels();
        MessageBoxW(g_hMain, L"Impossible de démarrer l'opération.", L"RRSL Launcher", MB_ICONERROR);
    }
}

static void DoGo(void)
{
    int nU = CountChecked(), nI = CountPkgs();
    BOOL wu = SendMessageW(g_hWU, BM_GETCHECK, 0, 0) == BST_CHECKED;

    if (g_busy) return;
    if (nU == 0 && nI == 0 && !wu) {
        MessageBoxW(g_hMain, L"Rien à faire : cochez des logiciels ou les mises à jour Windows.",
                    L"RRSL Launcher", MB_ICONINFORMATION);
        return;
    }

    WCHAR msg[4096] = L"";
    int listed = 0;
    if (nU) {
        WCHAR t[64];
        wnsprintfW(t, 64, L"Désinstaller (%d) :\n", nU);
        StrCatBuffW(msg, t, 4096);
        for (int i = 0; i < g_appCount; i++) {
            if (!g_apps[i].checked) continue;
            if (listed++ < 15) {
                StrCatBuffW(msg, L"   •  ", 4096);
                StrCatBuffW(msg, g_apps[i].name, 4096);
                if (!g_apps[i].silent) StrCatBuffW(msg, L"   (fenêtre du désinstalleur)", 4096);
                StrCatBuffW(msg, L"\n", 4096);
            }
        }
        if (listed > 15) StrCatBuffW(msg, L"   …\n", 4096);
        StrCatBuffW(msg, L"\n", 4096);
    }
    if (nI) {
        WCHAR t[64];
        wnsprintfW(t, 64, L"Installer (%d) :\n", nI);
        StrCatBuffW(msg, t, 4096);
        for (int i = 0; i < PKG_COUNT; i++)
            if (ListView_GetCheckState(g_hPkgs, i)) {
                StrCatBuffW(msg, L"   •  ", 4096);
                StrCatBuffW(msg, g_pkgs[i].name, 4096);
                StrCatBuffW(msg, L"\n", 4096);
            }
        StrCatBuffW(msg, L"\n", 4096);
    }
    if (wu) StrCatBuffW(msg, L"En parallèle : ouvrir Windows Update et lancer la recherche des mises à jour.\n\n", 4096);
    StrCatBuffW(msg, L"Lancer maintenant ?", 4096);
    if (MessageBoxW(g_hMain, msg, L"GO — confirmation", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON1) != IDYES)
        return;

    if (nU == 0 && nI == 0) {   /* seulement les mises à jour Windows */
        LaunchWindowsUpdate();
        SetStatus(L"Windows Update ouvert, recherche des mises à jour lancée");
        return;
    }

    GoJob *job = (GoJob *)calloc(1, sizeof(GoJob));
    if (!job) return;
    if (nU) {
        job->u = (UItem *)calloc((size_t)nU, sizeof(UItem));
        if (!job->u) { free(job); return; }
    }
    for (int i = 0; i < g_appCount && job->nU < nU; i++) {
        if (!g_apps[i].checked) continue;
        UItem *u = &job->u[job->nU++];
        u->app = i;
        lstrcpynW(u->name, g_apps[i].name, 260);
        lstrcpynW(u->cmd, g_apps[i].cmd, 1100);
        g_apps[i].state = AS_WAIT;
        SetAppRow(i);
    }
    for (int i = 0; i < PKG_COUNT; i++) {
        g_pkgs[i].state = PS_NONE;
        if (ListView_GetCheckState(g_hPkgs, i)) {
            job->idx[job->nI++] = i;
            g_pkgs[i].state = PS_WAITING;
        }
    }
    RefreshPkgs();
    StartJob(job, wu);
}

/* ------------------------------------------------------------------ */
/* Interface                                                           */
/* ------------------------------------------------------------------ */

/* Palette */
#define COL_BG        RGB(243, 245, 249)
#define COL_CARD      RGB(255, 255, 255)
#define COL_BORDER    RGB(226, 232, 240)
#define COL_FIELD     RGB(248, 250, 252)
#define COL_FIELD_BD  RGB(203, 213, 225)
#define COL_TEXT      RGB(15, 23, 42)
#define COL_TEXT2     RGB(100, 116, 139)
#define COL_ACCENT    RGB(37, 99, 235)
#define COL_ACCENT_LT RGB(219, 234, 254)
#define COL_ACCENT_DK RGB(29, 78, 216)
#define COL_OK        RGB(21, 128, 61)
#define COL_ERR       RGB(220, 38, 38)
#define COL_WARN      RGB(194, 65, 12)
#define COL_HEAD1     RGB(15, 23, 42)
#define COL_HEAD2     RGB(30, 64, 175)

/* ---- GDI+ (API plate, déclarée ici pour rester en C) ---- */
typedef struct { UINT32 GdiplusVersion; void *DebugEventCallback; BOOL SuppressBackgroundThread; BOOL SuppressExternalCodecs; } GdipStartupInput;
typedef void GpGraphics;
typedef void GpBrush;
typedef void GpPath;
typedef void GpPen;
int  WINAPI GdiplusStartup(ULONG_PTR *token, const GdipStartupInput *input, void *output);
int  WINAPI GdipCreateFromHDC(HDC hdc, GpGraphics **g);
int  WINAPI GdipDeleteGraphics(GpGraphics *g);
int  WINAPI GdipSetSmoothingMode(GpGraphics *g, int mode);
int  WINAPI GdipSetPixelOffsetMode(GpGraphics *g, int mode);
int  WINAPI GdipCreateSolidFill(DWORD argb, GpBrush **b);
int  WINAPI GdipDeleteBrush(GpBrush *b);
int  WINAPI GdipCreatePen1(DWORD argb, float width, int unit, GpPen **p);
int  WINAPI GdipDeletePen(GpPen *p);
int  WINAPI GdipCreatePath(int fillMode, GpPath **p);
int  WINAPI GdipDeletePath(GpPath *p);
int  WINAPI GdipAddPathArc(GpPath *p, float x, float y, float w, float h, float start, float sweep);
int  WINAPI GdipClosePathFigure(GpPath *p);
int  WINAPI GdipFillPath(GpGraphics *g, GpBrush *b, GpPath *p);
int  WINAPI GdipDrawPath(GpGraphics *g, GpPen *pen, GpPath *p);
int  WINAPI GdipFillEllipse(GpGraphics *g, GpBrush *b, float x, float y, float w, float h);
int  WINAPI GdipLoadImageFromFile(const WCHAR *file, void **image);
int  WINAPI GdipCreateBitmapFromScan0(INT w, INT h, INT stride, INT format, BYTE *scan0, void **bitmap);
int  WINAPI GdipGetImageGraphicsContext(void *image, GpGraphics **g);
int  WINAPI GdipSetInterpolationMode(GpGraphics *g, int mode);
int  WINAPI GdipDrawImageRectI(GpGraphics *g, void *image, INT x, INT y, INT w, INT h);
int  WINAPI GdipGetImageWidth(void *image, UINT *w);
int  WINAPI GdipGetImageHeight(void *image, UINT *h);
int  WINAPI GdipDisposeImage(void *image);

#define ARGBA(c, a) (((DWORD)(a) << 24) | ((DWORD)GetRValue(c) << 16) | ((DWORD)GetGValue(c) << 8) | GetBValue(c))
#define ARGB(c) ARGBA(c, 255)

static ULONG_PTR  g_gdip;
static HFONT      g_fBody, g_fBold, g_fTitle, g_fSub, g_fSection, g_fSmall, g_fGo, g_fPin, g_fIcon, g_fBadge;
static HBRUSH     g_brCard, g_brField;
static HICON      g_appIcon;
static HIMAGELIST g_ilApps, g_ilPkgs;
static WCHAR      g_computer[64];
static RECT       g_rcLeft, g_rcRight, g_rcSearchField;
static int        g_div[1];
static BOOL       g_focusSearch;
static int        g_headH;

static void PathRound(GpPath *p, float x, float y, float w, float h, float r)
{
    float d = r * 2;
    if (d > w) d = w;
    if (d > h) d = h;
    GdipAddPathArc(p, x, y, d, d, 180, 90);
    GdipAddPathArc(p, x + w - d, y, d, d, 270, 90);
    GdipAddPathArc(p, x + w - d, y + h - d, d, d, 0, 90);
    GdipAddPathArc(p, x, y + h - d, d, d, 90, 90);
    GdipClosePathFigure(p);
}

static void FillRoundA(GpGraphics *g, const RECT *r, float rad, DWORD fill, BOOL border, COLORREF bd)
{
    GpPath *p = NULL;
    GpBrush *b = NULL;
    if (GdipCreatePath(0, &p) != 0) return;
    PathRound(p, (float)r->left, (float)r->top, (float)(r->right - r->left), (float)(r->bottom - r->top), rad);
    if (GdipCreateSolidFill(fill, &b) == 0) { GdipFillPath(g, b, p); GdipDeleteBrush(b); }
    GdipDeletePath(p);
    if (border) {
        GpPen *pen = NULL;
        if (GdipCreatePath(0, &p) != 0) return;
        PathRound(p, r->left + 0.5f, r->top + 0.5f, (float)(r->right - r->left) - 1, (float)(r->bottom - r->top) - 1, rad);
        if (GdipCreatePen1(ARGB(bd), 1.0f, 2, &pen) == 0) { GdipDrawPath(g, pen, p); GdipDeletePen(pen); }
        GdipDeletePath(p);
    }
}

static void FillRound(GpGraphics *g, const RECT *r, float rad, COLORREF fill, BOOL border, COLORREF bd)
{
    FillRoundA(g, r, rad, ARGB(fill), border, bd);
}

static void Circle(GpGraphics *g, float x, float y, float d, DWORD argb)
{
    GpBrush *b = NULL;
    if (GdipCreateSolidFill(argb, &b) == 0) { GdipFillEllipse(g, b, x, y, d, d); GdipDeleteBrush(b); }
}

static void Text(HDC dc, HFONT f, COLORREF c, const WCHAR *t, RECT *r, UINT fmt)
{
    SelectObject(dc, f);
    SetTextColor(dc, c);
    DrawTextW(dc, t, -1, r, fmt | DT_NOPREFIX);
}

static int TextW(HDC dc, HFONT f, const WCHAR *t)
{
    SIZE sz = { 0, 0 };
    SelectObject(dc, f);
    GetTextExtentPoint32W(dc, t, (int)wcslen(t), &sz);
    return sz.cx;
}

static RECT CtlRect(HWND h)
{
    RECT r;
    GetWindowRect(h, &r);
    MapWindowPoints(NULL, g_hMain, (POINT *)&r, 2);
    return r;
}

/* ---- badges (carré arrondi + initiales), lissés à la main ---- */

static HBITMAP MakeBadge(int sz, COLORREF col, const WCHAR *txt)
{
    BITMAPINFO bi;
    BYTE *px = NULL, *mk = NULL;
    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = sz;
    bi.bmiHeader.biHeight = -sz;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    HBITMAP bmp = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, (void **)&px, NULL, 0);
    HBITMAP mask = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, (void **)&mk, NULL, 0);
    if (!bmp || !mask) { if (bmp) DeleteObject(bmp); if (mask) DeleteObject(mask); return NULL; }

    HDC dc = CreateCompatibleDC(NULL);
    HGDIOBJ old = SelectObject(dc, mask);
    memset(mk, 0, (size_t)sz * sz * 4);
    int fh = sz * (wcslen(txt) > 1 ? 44 : 56) / 100;
    HFONT f = CreateFontW(-fh, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                          ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HGDIOBJ oldF = SelectObject(dc, f);
    SetTextColor(dc, RGB(255, 255, 255));
    SetBkMode(dc, TRANSPARENT);
    RECT r = { 0, 0, sz, sz };
    DrawTextW(dc, txt, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    GdiFlush();
    SelectObject(dc, oldF);
    DeleteObject(f);
    SelectObject(dc, old);
    DeleteDC(dc);

    float half = sz / 2.0f, rad = sz * 0.27f, inner = half - 0.5f - rad;
    for (int y = 0; y < sz; y++) {
        for (int x = 0; x < sz; x++) {
            float dx = fabsf(x + 0.5f - half) - inner, dy = fabsf(y + 0.5f - half) - inner;
            if (dx < 0) dx = 0;
            if (dy < 0) dy = 0;
            float d = sqrtf(dx * dx + dy * dy) - rad;
            float cov = 0.5f - d;
            if (cov < 0) cov = 0;
            if (cov > 1) cov = 1;
            int i = (y * sz + x) * 4;
            float t = mk[i + 2] / 255.0f;
            float R = GetRValue(col) * (1 - t) + 255 * t;
            float G = GetGValue(col) * (1 - t) + 255 * t;
            float B = GetBValue(col) * (1 - t) + 255 * t;
            px[i + 0] = (BYTE)(B * cov + 0.5f);
            px[i + 1] = (BYTE)(G * cov + 0.5f);
            px[i + 2] = (BYTE)(R * cov + 0.5f);
            px[i + 3] = (BYTE)(255 * cov + 0.5f);
        }
    }
    DeleteObject(mask);
    return bmp;
}

static int AddBadge(HIMAGELIST il, int sz, COLORREF col, const WCHAR *txt)
{
    HBITMAP b = MakeBadge(sz, col, txt);
    int idx = -1;
    if (b) { idx = ImageList_Add(il, b, NULL); DeleteObject(b); }
    return idx;
}

static void ParseIconPath(const WCHAR *src, WCHAR *path, int *idx)
{
    WCHAR *c;
    lstrcpynW(path, src, MAX_PATH + 16);
    StrTrimW(path, L" \t\"");
    *idx = 0;
    c = wcsrchr(path, L',');
    if (c) {
        WCHAR *n = c + 1;
        while (*n == L' ') n++;
        if ((*n == L'-' && n[1] >= L'0' && n[1] <= L'9') || (*n >= L'0' && *n <= L'9')) {
            *idx = _wtoi(n);
            *c = 0;
        }
    }
    StrTrimW(path, L" \t\"");
}

static const COLORREF g_palette[] = {
    RGB(37, 99, 235), RGB(124, 58, 237), RGB(219, 39, 119), RGB(234, 88, 12),
    RGB(22, 163, 74), RGB(8, 145, 178), RGB(79, 70, 229), RGB(202, 138, 4),
};

static void BuildAppImages(void)
{
    int sz = S(20);
    HIMAGELIST il = ImageList_Create(sz, sz, ILC_COLOR32, g_appCount + 1, 16);
    if (!il) return;
    for (int i = 0; i < g_appCount; i++) {
        App *a = &g_apps[i];
        a->img = -1;
        if (a->icon[0]) {
            WCHAR path[MAX_PATH + 16];
            int idx;
            HICON hi = NULL;
            ParseIconPath(a->icon, path, &idx);
            if (path[0] && SHDefExtractIconW(path, idx, 0, &hi, NULL, (UINT)sz) == S_OK && hi) {
                a->img = ImageList_AddIcon(il, hi);
                DestroyIcon(hi);
            }
        }
        if (a->img < 0) {
            WCHAR t[2] = { L'?', 0 };
            unsigned h = 0;
            for (const WCHAR *p = a->name; *p; p++) {
                h = h * 31 + (unsigned)*p;
                if (t[0] == L'?' && IsCharAlphaNumericW(*p)) t[0] = (WCHAR)(UINT_PTR)CharUpperW((LPWSTR)(UINT_PTR)*p);
            }
            a->img = AddBadge(il, sz, g_palette[h % 8], t);
        }
    }
    HIMAGELIST old = ListView_SetImageList(g_hApps, il, LVSIL_SMALL);
    if (old && old != il) ImageList_Destroy(old);
    g_ilApps = il;
}

/* Ajoute une image (png, ico…) redimensionnée en gardant ses proportions ; -1 si illisible */
static int AddImageFile(HIMAGELIST il, int sz, const WCHAR *file)
{
    void *img = NULL, *bmp = NULL;
    GpGraphics *g = NULL;
    UINT w = 0, h = 0;
    BYTE *bits = NULL;
    BITMAPINFO bi;
    int idx = -1;

    if (GdipLoadImageFromFile(file, &img) != 0 || !img) return -1;
    GdipGetImageWidth(img, &w);
    GdipGetImageHeight(img, &h);
    if (w < 8 || h < 8) { GdipDisposeImage(img); return -1; }

    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = sz;
    bi.bmiHeader.biHeight = -sz;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    HBITMAP hbm = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    if (!hbm) { GdipDisposeImage(img); return -1; }
    memset(bits, 0, (size_t)sz * sz * 4);

    if (GdipCreateBitmapFromScan0(sz, sz, sz * 4, 0x000E200B /* 32bpp PARGB */, bits, &bmp) == 0 &&
        GdipGetImageGraphicsContext(bmp, &g) == 0) {
        int dw = sz, dh = sz;
        if (w > h) dh = (int)((long long)sz * h / w); else if (h > w) dw = (int)((long long)sz * w / h);
        GdipSetInterpolationMode(g, 7);    /* bicubique haute qualité */
        GdipSetPixelOffsetMode(g, 4);
        GdipDrawImageRectI(g, img, (sz - dw) / 2, (sz - dh) / 2, dw, dh);
        GdipDeleteGraphics(g);
        GdiFlush();
        idx = ImageList_Add(il, hbm, NULL);
    }
    if (bmp) GdipDisposeImage(bmp);
    GdipDisposeImage(img);
    DeleteObject(hbm);
    return idx;
}

/* Icône du logiciel s'il est déjà installé sur le poste */
static int AddInstalledIcon(HIMAGELIST il, int sz, const Pkg *p)
{
    for (int k = 0; k < g_appCount; k++) {
        const App *a = &g_apps[k];
        if (!a->icon[0] || !StrStrIW(a->name, p->match)) continue;
        WCHAR path[MAX_PATH + 16];
        int idx;
        HICON hi = NULL;
        ParseIconPath(a->icon, path, &idx);
        if (path[0] && SHDefExtractIconW(path, idx, 0, &hi, NULL, (UINT)sz) == S_OK && hi) {
            int r = ImageList_AddIcon(il, hi);
            DestroyIcon(hi);
            if (r >= 0) return r;
        }
    }
    return -1;
}

static void BuildPkgImages(void)
{
    int sz = S(22);
    if (!g_hPkgs) return;
    HIMAGELIST il = ImageList_Create(sz, sz, ILC_COLOR32, PKG_COUNT + 1, 0);
    if (!il) return;
    for (int i = 0; i < PKG_COUNT; i++) {
        const Pkg *p = &g_pkgs[i];
        int r = AddInstalledIcon(il, sz, p);
        if (r < 0 && p->iconUrl) {
            WCHAR file[MAX_PATH];
            if (IconCacheFile(p->iconUrl, file) && GetFileAttributesW(file) != INVALID_FILE_ATTRIBUTES)
                r = AddImageFile(il, sz, file);
        }
        if (r < 0) r = AddBadge(il, sz, p->color, p->badge);
        if (r < 0) AddBadge(il, sz, RGB(100, 116, 139), L"?");
    }
    HIMAGELIST old = ListView_SetImageList(g_hPkgs, il, LVSIL_SMALL);
    if (old && old != il) ImageList_Destroy(old);
    g_ilPkgs = il;
}

/* Remplit la liste de droite à partir du catalogue */
static void FillPkgList(void)
{
    WCHAR cats[MAX_PKGS][64];
    int ncat = 0;

    ListView_DeleteAllItems(g_hPkgs);
    ListView_RemoveAllGroups(g_hPkgs);
    ListView_EnableGroupView(g_hPkgs, TRUE);

    /* catégories, dans l'ordre de première apparition dans le catalogue */
    for (int i = 0; i < PKG_COUNT; i++) {
        const WCHAR *c = g_pkgs[i].category[0] ? g_pkgs[i].category : L"Autres";
        BOOL seen = FALSE;
        for (int k = 0; k < ncat; k++) if (!lstrcmpiW(cats[k], c)) { seen = TRUE; break; }
        if (!seen && ncat < MAX_PKGS) lstrcpynW(cats[ncat++], c, 64);
    }
    for (int k = 0; k < ncat; k++) {
        LVGROUP grp;
        ZeroMemory(&grp, sizeof(grp));
        grp.cbSize = sizeof(grp);
        grp.mask = LVGF_HEADER | LVGF_GROUPID | LVGF_STATE;
        grp.pszHeader = cats[k];
        grp.iGroupId = k;
        grp.state = LVGS_COLLAPSIBLE;
        grp.stateMask = LVGS_COLLAPSIBLE;
        ListView_InsertGroup(g_hPkgs, -1, &grp);
    }

    for (int i = 0; i < PKG_COUNT; i++) {
        const WCHAR *c = g_pkgs[i].category[0] ? g_pkgs[i].category : L"Autres";
        int g = 0;
        LVITEMW it;
        for (int k = 0; k < ncat; k++) if (!lstrcmpiW(cats[k], c)) { g = k; break; }
        ZeroMemory(&it, sizeof(it));
        it.mask = LVIF_TEXT | LVIF_IMAGE | LVIF_GROUPID;
        it.iItem = i;
        it.iImage = i;
        it.iGroupId = g;
        it.pszText = g_pkgs[i].name;
        ListView_InsertItem(g_hPkgs, &it);
    }
}

/* ---- boutons dessinés ---- */

static LRESULT CALLBACK BtnSub(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR ref)
{
    (void)ref;
    switch (msg) {
    case WM_MOUSEMOVE:
        if (!GetPropW(h, L"hover")) {
            TRACKMOUSEEVENT t = { sizeof(t), TME_LEAVE, h, 0 };
            SetPropW(h, L"hover", (HANDLE)1);
            TrackMouseEvent(&t);
            InvalidateRect(h, NULL, FALSE);
        }
        break;
    case WM_MOUSELEAVE:
        RemovePropW(h, L"hover");
        InvalidateRect(h, NULL, FALSE);
        break;
    case WM_SETCURSOR:
        if (IsWindowEnabled(h)) { SetCursor(LoadCursorW(NULL, IDC_HAND)); return TRUE; }
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_NCDESTROY:
        RemovePropW(h, L"hover");
        RemoveWindowSubclass(h, BtnSub, id);
        break;
    }
    return DefSubclassProc(h, msg, wp, lp);
}

static void DrawButton(const DRAWITEMSTRUCT *d)
{
    int w = d->rcItem.right - d->rcItem.left, h = d->rcItem.bottom - d->rcItem.top;
    HDC mem = CreateCompatibleDC(d->hDC);
    HBITMAP bmp = CreateCompatibleBitmap(d->hDC, w, h);
    HGDIOBJ oldB = SelectObject(mem, bmp);
    BOOL dis = (d->itemState & ODS_DISABLED) != 0;
    BOOL down = (d->itemState & ODS_SELECTED) != 0;
    BOOL hover = GetPropW(d->hwndItem, L"hover") != NULL;
    BOOL go = d->hwndItem == g_hGo, blue = FALSE;
    COLORREF bg = go ? COL_BG : COL_CARD, fill, text, bd = 0;
    BOOL border = FALSE;
    const WCHAR *glyph = NULL;
    HFONT font = go ? g_fGo : g_fBold;
    RECT r = { 0, 0, w, h };
    WCHAR label[64];

    HBRUSH br = CreateSolidBrush(bg);
    FillRect(mem, &r, br);
    DeleteObject(br);

    if (d->hwndItem == g_hCheckUpd) {
        RECT wr, cr;
        GetWindowRect(d->hwndItem, &wr);
        MapWindowPoints(NULL, g_hMain, (POINT *)&wr, 2);
        GetClientRect(g_hMain, &cr);
        int cx = (wr.left + wr.right) / 2, W = cr.right > 0 ? cr.right : 1;
        bg = RGB(GetRValue(COL_HEAD1) + (GetRValue(COL_HEAD2) - GetRValue(COL_HEAD1)) * cx / W,
                 GetGValue(COL_HEAD1) + (GetGValue(COL_HEAD2) - GetGValue(COL_HEAD1)) * cx / W,
                 GetBValue(COL_HEAD1) + (GetBValue(COL_HEAD2) - GetBValue(COL_HEAD1)) * cx / W);
        br = CreateSolidBrush(bg);
        FillRect(mem, &r, br);
        DeleteObject(br);
        int a = dis ? 20 : down ? 90 : hover ? 64 : 38;
        fill = RGB(GetRValue(bg) + (255 - GetRValue(bg)) * a / 255,
                   GetGValue(bg) + (255 - GetGValue(bg)) * a / 255,
                   GetBValue(bg) + (255 - GetBValue(bg)) * a / 255);
        text = dis ? RGB(191, 219, 254) : RGB(255, 255, 255);
        glyph = L"\uE895";
    } else if (go) {
        fill = dis ? RGB(148, 163, 184) : down ? RGB(20, 83, 45) : hover ? RGB(21, 128, 61) : RGB(22, 163, 74);
        text = RGB(255, 255, 255);
        glyph = g_busy ? L"\uE916" : L"\uE768";
    } else if (blue) {
        fill = dis ? RGB(191, 219, 254) : down ? RGB(30, 64, 175) : hover ? COL_ACCENT_DK : COL_ACCENT;
        text = RGB(255, 255, 255);
        glyph = L"\uE896";
    } else {
        fill = dis ? COL_FIELD : down ? COL_BORDER : hover ? RGB(241, 245, 249) : COL_CARD;
        text = dis ? RGB(148, 163, 184) : COL_TEXT;
        border = TRUE;
        bd = hover ? RGB(148, 163, 184) : COL_FIELD_BD;
        glyph = L"\uE72C";
    }

    GpGraphics *g = NULL;
    if (GdipCreateFromHDC(mem, &g) == 0) {
        GdipSetSmoothingMode(g, 4);
        GdipSetPixelOffsetMode(g, 4);
        FillRound(g, &r, (float)S(go ? 10 : 8), fill, border, bd);
        GdipDeleteGraphics(g);
    }

    GetWindowTextW(d->hwndItem, label, 64);
    SetBkMode(mem, TRANSPARENT);
    int gap = S(go ? 12 : 8);
    int gw = glyph ? TextW(mem, go ? g_fPin : g_fIcon, glyph) : 0;
    int tw = TextW(mem, font, label);
    int x = (w - (gw + (glyph ? gap : 0) + tw)) / 2;
    if (glyph) {
        RECT gr = { x, 0, x + gw, h };
        Text(mem, go ? g_fPin : g_fIcon, text, glyph, &gr, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
        x += gw + gap;
    }
    RECT tr = { x, 0, x + tw + 2, h };
    Text(mem, font, text, label, &tr, DT_SINGLELINE | DT_VCENTER | DT_LEFT);

    BitBlt(d->hDC, d->rcItem.left, d->rcItem.top, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldB);
    DeleteObject(bmp);
    DeleteDC(mem);
}

/* ---- couleurs des listes ---- */

static LRESULT ListCustomDraw(NMLVCUSTOMDRAW *cd, BOOL apps)
{
    switch (cd->nmcd.dwDrawStage) {
    case CDDS_PREPAINT:
        return CDRF_NOTIFYITEMDRAW;
    case CDDS_ITEMPREPAINT:
        return CDRF_NOTIFYSUBITEMDRAW;
    case CDDS_ITEMPREPAINT | CDDS_SUBITEM: {
        int col = cd->iSubItem;
        HFONT f = g_fBody;
        COLORREF c = COL_TEXT;
        if (apps) {
            LPARAM li = cd->nmcd.lItemlParam;
            if (li < 0 || li >= g_appCount) return CDRF_DODEFAULT;
            const App *a = &g_apps[li];
            switch (col) {
            case 0: if (a->checked) { f = g_fBold; c = COL_ACCENT_DK; } break;
            case 1: case 2: c = COL_TEXT2; break;
            case 3: c = a->silent ? COL_TEXT2 : COL_WARN; break;
            case 4:
                f = g_fBold;
                c = a->state == AS_OK ? COL_OK : (a->state == AS_STILL || a->state == AS_FAIL) ? COL_ERR : COL_ACCENT;
                break;
            }
        } else {
            int i = (int)cd->nmcd.dwItemSpec;
            if (i < 0 || i >= PKG_COUNT) return CDRF_DODEFAULT;
            const Pkg *p = &g_pkgs[i];
            if (col == 0) {
                f = g_fBold;
            } else {
                switch (p->state) {
                case PS_OK:     c = COL_OK; f = g_fBold; break;
                case PS_FAILED: c = COL_ERR; f = g_fBold; break;
                case PS_NONE:   c = p->installed ? COL_OK : COL_TEXT2; break;
                default:        c = COL_ACCENT; f = g_fBold; break;
                }
            }
        }
        SelectObject(cd->nmcd.hdc, f);
        cd->clrText = c;
        return CDRF_NEWFONT;
    }
    }
    return CDRF_DODEFAULT;
}

/* ---- dessin de la fenêtre ---- */

static void DrawSection(HDC dc, GpGraphics *g, const Section *s, BOOL shapes)
{
    int d = S(26);
    if (shapes) {
        Circle(g, (float)s->x, (float)s->y, (float)d, ARGB(COL_ACCENT));
        int tw = TextW(dc, g_fSection, s->title);
        WCHAR pill[64] = L"";
        if (s->pill) lstrcpynW(pill, s->pill, 64);
        else if (s->count > 0) wnsprintfW(pill, 64, L"%d sélectionné%s", s->count, s->count > 1 ? L"s" : L"");
        if (pill[0]) {
            int pw = TextW(dc, g_fSmall, pill) + S(20);
            RECT pr = { s->x + d + S(12) + tw + S(10), s->y + S(3), 0, s->y + d - S(3) };
            pr.right = pr.left + pw;
            FillRound(g, &pr, (float)S(10), s->pill ? COL_BG : COL_ACCENT_LT, FALSE, 0);
        }
        return;
    }
    WCHAR num[4];
    wnsprintfW(num, 4, L"%d", s->num);
    RECT nr = { s->x, s->y, s->x + d, s->y + d };
    Text(dc, g_fBadge, RGB(255, 255, 255), num, &nr, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    int tw = TextW(dc, g_fSection, s->title);
    RECT tr = { s->x + d + S(12), s->y, s->x + d + S(12) + tw + 4, s->y + d };
    Text(dc, g_fSection, COL_TEXT, s->title, &tr, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    WCHAR pill[64] = L"";
    if (s->pill) lstrcpynW(pill, s->pill, 64);
    else if (s->count > 0) wnsprintfW(pill, 64, L"%d sélectionné%s", s->count, s->count > 1 ? L"s" : L"");
    if (pill[0]) {
        int pw = TextW(dc, g_fSmall, pill) + S(20);
        RECT pr = { tr.right - 4 + S(10), s->y + S(3), 0, s->y + d - S(3) };
        pr.right = pr.left + pw;
        Text(dc, g_fSmall, s->pill ? COL_TEXT2 : COL_ACCENT_DK, pill, &pr, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    }
}

static void Paint(HDC hdc)
{
    RECT rc;
    GetClientRect(g_hMain, &rc);
    if (rc.right <= 0 || rc.bottom <= 0) return;
    HDC dc = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
    HGDIOBJ oldB = SelectObject(dc, bmp);
    SetBkMode(dc, TRANSPARENT);

    HBRUSH br = CreateSolidBrush(COL_BG);
    FillRect(dc, &rc, br);
    DeleteObject(br);

    /* bandeau */
    TRIVERTEX v[2] = {
        { 0, 0, (COLOR16)(GetRValue(COL_HEAD1) << 8), (COLOR16)(GetGValue(COL_HEAD1) << 8), (COLOR16)(GetBValue(COL_HEAD1) << 8), 0xFF00 },
        { rc.right, g_headH, (COLOR16)(GetRValue(COL_HEAD2) << 8), (COLOR16)(GetGValue(COL_HEAD2) << 8), (COLOR16)(GetBValue(COL_HEAD2) << 8), 0xFF00 },
    };
    GRADIENT_RECT gr = { 0, 1 };
    GradientFill(dc, v, 2, &gr, 1, GRADIENT_FILL_RECT_H);

    int m = S(18);
    int iconSz = S(44);
    if (g_appIcon) DrawIconEx(dc, m, (g_headH - iconSz) / 2, g_appIcon, iconSz, iconSz, 0, NULL, DI_NORMAL);
    RECT t1 = { m + iconSz + S(14), S(14), rc.right / 2, S(14) + S(32) };
    Text(dc, g_fTitle, RGB(255, 255, 255), L"RRSL Launcher", &t1, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    RECT t2 = { t1.left, t1.bottom, rc.right / 2 + S(100), t1.bottom + S(20) };
    Text(dc, g_fSub, RGB(191, 219, 254), L"Désinstallation  ·  Installation  ·  Mises à jour Windows", &t2,
         DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);

    /* pastille administrateur + nom du poste */
    const WCHAR *adm = L"Mode administrateur";
    int aw = TextW(dc, g_fSmall, adm) + S(36);
    RECT ap = { rc.right - m - aw, S(16), rc.right - m, S(16) + S(26) };
    WCHAR pc[128];
    wnsprintfW(pc, 128, L"Poste : %s   ·   v%s", g_computer, APP_VERSION);
    RECT pcr = { rc.right / 2, ap.bottom + S(6), rc.right - m, ap.bottom + S(26) };

    GpGraphics *g = NULL;
    BOOL gOk = GdipCreateFromHDC(dc, &g) == 0;
    if (gOk) {
        GdipSetSmoothingMode(g, 4);
        GdipSetPixelOffsetMode(g, 4);
        FillRoundA(g, &ap, (float)S(13), ARGBA(RGB(255, 255, 255), 38), FALSE, 0);
        Circle(g, (float)(ap.left + S(12)), (float)(ap.top + S(9)), (float)S(8), ARGB(RGB(34, 197, 94)));

        /* cartes avec ombre douce */
        RECT sh;
        for (int k = 0; k < 2; k++) {
            RECT *c = k ? &g_rcRight : &g_rcLeft;
            sh = *c;
            OffsetRect(&sh, 0, S(2));
            FillRoundA(g, &sh, (float)S(12), ARGBA(RGB(15, 23, 42), 14), FALSE, 0);
            FillRound(g, c, (float)S(12), COL_CARD, TRUE, COL_BORDER);
        }

        /* champs de saisie */
        FillRound(g, &g_rcSearchField, (float)S(8), COL_FIELD, TRUE, g_focusSearch ? COL_ACCENT : COL_FIELD_BD);

        for (int k = 0; k < 3; k++) DrawSection(dc, g, &g_sec[k], TRUE);

        /* barre de progression */
        RECT track = { g_rcFooter.left, g_rcFooter.bottom - S(12), g_rcFooter.right, g_rcFooter.bottom - S(4) };
        FillRound(g, &track, (float)S(4), COL_BORDER, FALSE, 0);
        if (g_progMax > 0 && (g_progPos > 0 || g_busy)) {
            RECT fillR = track;
            int w = track.right - track.left;
            int fw = g_progPos >= g_progMax ? w : (int)((long long)w * g_progPos / g_progMax);
            if (fw < S(8)) fw = S(8);
            fillR.right = fillR.left + fw;
            FillRound(g, &fillR, (float)S(4), g_progPos >= g_progMax ? COL_OK : COL_ACCENT, FALSE, 0);
        }
        GdipDeleteGraphics(g);
    }

    RECT at = { ap.left + S(26), ap.top, ap.right - S(10), ap.bottom };
    Text(dc, g_fSmall, RGB(255, 255, 255), adm, &at, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    Text(dc, g_fSmall, RGB(191, 219, 254), pc, &pcr, DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_END_ELLIPSIS);

    for (int k = 0; k < 3; k++) DrawSection(dc, g, &g_sec[k], FALSE);

    /* loupe dans le champ de recherche */
    RECT lr = { g_rcSearchField.left + S(10), g_rcSearchField.top, g_rcSearchField.left + S(34), g_rcSearchField.bottom };
    Text(dc, g_fIcon, COL_TEXT2, L"\uE721", &lr, DT_SINGLELINE | DT_VCENTER | DT_CENTER);


    /* séparateurs dans la carte de droite */
    br = CreateSolidBrush(COL_BORDER);
    for (int k = 0; k < 1; k++) {
        RECT ln = { g_rcRight.left + S(18), g_div[k], g_rcRight.right - S(18), g_div[k] + 1 };
        FillRect(dc, &ln, br);
    }
    /* contour des listes */
    RECT lv = CtlRect(g_hApps);
    InflateRect(&lv, 1, 1);
    FrameRect(dc, &lv, br);
    lv = CtlRect(g_hPkgs);
    InflateRect(&lv, 1, 1);
    FrameRect(dc, &lv, br);
    DeleteObject(br);

    /* pied : état + avancement */
    RECT st = { g_rcFooter.left, g_rcFooter.top, g_rcFooter.right - S(80), g_rcFooter.bottom - S(16) };
    Text(dc, g_busy ? g_fBold : g_fBody, g_busy ? COL_TEXT : COL_TEXT2, g_status, &st,
         DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
    if (g_progMax > 0 && (g_busy || g_progPos > 0)) {
        WCHAR pr[32];
        wnsprintfW(pr, 32, L"%d / %d", g_progPos, g_progMax);
        RECT prr = { g_rcFooter.right - S(80), g_rcFooter.top, g_rcFooter.right, g_rcFooter.bottom - S(16) };
        Text(dc, g_fBold, COL_TEXT2, pr, &prr, DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
    }

    BitBlt(hdc, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldB);
    DeleteObject(bmp);
    DeleteDC(dc);
}

static void PlaceSection(int i, int x, int y, int w)
{
    g_sec[i].x = x;
    g_sec[i].y = y;
    g_sec[i].w = w;
}

static void Layout(void)
{
    RECT rc;
    GetClientRect(g_hMain, &rc);

    int m = S(18), gap = S(18), p = S(20);
    int goH = S(52);
    int goTop = rc.bottom - m - goH;
    int top = g_headH + m;
    int cardBottom = goTop - S(16);
    int lw = (rc.right - 2 * m - gap) * 57 / 100;

    SetRect(&g_rcLeft, m, top, m + lw, cardBottom);
    SetRect(&g_rcRight, m + lw + gap, top, rc.right - m, cardBottom);
    SetRect(&g_rcFooter, m, goTop, m + lw, goTop + goH);

    /* gauche */
    int x = g_rcLeft.left + p, w = lw - 2 * p, y = top + p;
    PlaceSection(0, x, y, w);
    y += S(26) + S(16);
    int fieldH = S(38), eh = S(22);
    SetRect(&g_rcSearchField, x, y, x + w - S(142), y + fieldH);
    MoveWindow(g_hSearch, g_rcSearchField.left + S(38), y + (fieldH - eh) / 2,
               g_rcSearchField.right - g_rcSearchField.left - S(48), eh, TRUE);
    MoveWindow(g_hRefresh, x + w - S(130), y, S(130), fieldH, TRUE);
    y += fieldH + S(14);
    MoveWindow(g_hApps, x, y, w, g_rcLeft.bottom - p - y, TRUE);
    {
        int nameW = w - S(90) - S(140) - S(100) - S(130) - GetSystemMetrics(SM_CXVSCROLL) - S(6);
        if (nameW < S(180)) nameW = S(180);
        ListView_SetColumnWidth(g_hApps, 0, nameW);
    }

    /* droite : section 3 calée en bas, la liste des logiciels prend le reste */
    int rx = g_rcRight.left + p, rw = g_rcRight.right - g_rcRight.left - 2 * p;
    int bottom = g_rcRight.bottom - p;

    y = bottom - S(24);
    MoveWindow(g_hWU, rx, y, rw, S(24), TRUE);
    y -= S(12) + S(26);
    PlaceSection(2, rx, y, rw);
    y -= S(18);
    g_div[0] = y;

    int ly = top + p;
    PlaceSection(1, rx, ly, rw);
    ly += S(26) + S(14);
    int avail = g_div[0] - S(18) - ly;
    DWORD vr = ListView_ApproximateViewRect(g_hPkgs, -1, -1, PKG_COUNT);
    int ph = HIWORD(vr) + S(2);
    if (ph > avail) ph = avail;
    if (ph < S(80)) ph = S(80);
    MoveWindow(g_hPkgs, rx, ly, rw, ph, TRUE);
    {
        int sb = ph < HIWORD(vr) ? GetSystemMetrics(SM_CXVSCROLL) : 0;
        ListView_SetColumnWidth(g_hPkgs, 0, S(220));
        ListView_SetColumnWidth(g_hPkgs, 1, rw - S(220) - S(4) - sb);
    }

    MoveWindow(g_hGo, g_rcRight.left, goTop, g_rcRight.right - g_rcRight.left, goH, TRUE);

    /* bouton « Vérifier les mises à jour » dans le bandeau, à gauche de la pastille administrateur */
    {
        HDC dc = GetDC(g_hMain);
        int aw = TextW(dc, g_fSmall, L"Mode administrateur") + S(36);
        ReleaseDC(g_hMain, dc);
        int bw = S(236), bx = rc.right - S(18) - aw - S(14) - bw;
        if (bx < S(420)) bx = S(420);
        MoveWindow(g_hCheckUpd, bx, S(14), bw, S(30), TRUE);
    }
    InvalidateRect(g_hMain, NULL, FALSE);
}

static void AddColumn(HWND list, int idx, const WCHAR *title, int width, int fmt)
{
    LVCOLUMNW c;
    ZeroMemory(&c, sizeof(c));
    c.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT | LVCF_SUBITEM;
    c.pszText = (LPWSTR)title;
    c.cx = S(width);
    c.fmt = fmt;
    c.iSubItem = idx;
    ListView_InsertColumn(list, idx, &c);
}

static HWND Ctl(const WCHAR *cls, const WCHAR *text, DWORD style, DWORD ex, int id)
{
    return CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, g_hMain,
                           (HMENU)(INT_PTR)id, g_hInst, NULL);
}

static HFONT MkFont(int px, int weight, const WCHAR *face)
{
    return CreateFontW(-px, 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
}

static HWND MkButton(const WCHAR *text, int id)
{
    HWND h = Ctl(L"BUTTON", text, WS_TABSTOP | BS_OWNERDRAW, 0, id);
    SetWindowSubclass(h, BtnSub, (UINT_PTR)id, 0);
    return h;
}

static void CreateUi(void)
{
    g_fBody    = MkFont(S(14), FW_NORMAL, L"Segoe UI");
    g_fBold    = MkFont(S(14), FW_SEMIBOLD, L"Segoe UI");
    g_fTitle   = MkFont(S(26), FW_BOLD, L"Segoe UI");
    g_fSub     = MkFont(S(13), FW_NORMAL, L"Segoe UI");
    g_fSection = MkFont(S(16), FW_SEMIBOLD, L"Segoe UI");
    g_fSmall   = MkFont(S(12), FW_SEMIBOLD, L"Segoe UI");
    g_fGo      = MkFont(S(20), FW_BOLD, L"Segoe UI");
    g_fPin     = MkFont(S(20), FW_SEMIBOLD, L"Segoe UI");
    g_fIcon    = MkFont(S(15), FW_NORMAL, L"Segoe MDL2 Assets");
    g_fBadge   = MkFont(S(13), FW_BOLD, L"Segoe UI");
    g_hFont = g_fBody;
    g_hBold = g_fBold;
    g_hBig = g_fGo;
    g_brCard = CreateSolidBrush(COL_CARD);
    g_brField = CreateSolidBrush(COL_FIELD);
    g_headH = S(84);

    /* gauche */
    g_hSearch = Ctl(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, 0, IDC_SEARCH);
    SendMessageW(g_hSearch, EM_SETCUEBANNER, TRUE, (LPARAM)L"Rechercher un logiciel ou un éditeur…");
    g_hRefresh = MkButton(L"Actualiser", IDC_REFRESH);
    g_hCheckUpd = MkButton(L"Vérifier les mises à jour", IDC_CHECKUPD);

    g_hApps = Ctl(WC_LISTVIEWW, L"", WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS, 0, IDC_LIST_APPS);
    ListView_SetExtendedListViewStyle(g_hApps, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER |
                                      LVS_EX_LABELTIP | LVS_EX_CHECKBOXES);
    SetWindowTheme(g_hApps, L"Explorer", NULL);
    AddColumn(g_hApps, 0, L"Nom", 260, LVCFMT_LEFT);
    AddColumn(g_hApps, 1, L"Version", 90, LVCFMT_LEFT);
    AddColumn(g_hApps, 2, L"Éditeur", 140, LVCFMT_LEFT);
    AddColumn(g_hApps, 3, L"Mode", 100, LVCFMT_LEFT);
    AddColumn(g_hApps, 4, L"État", 130, LVCFMT_LEFT);

    /* droite */
    g_hPkgs = Ctl(WC_LISTVIEWW, L"", WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER,
                  0, IDC_LIST_PKGS);
    ListView_SetExtendedListViewStyle(g_hPkgs, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_CHECKBOXES |
                                      LVS_EX_LABELTIP);
    SetWindowTheme(g_hPkgs, L"Explorer", NULL);
    AddColumn(g_hPkgs, 0, L"Logiciel", 220, LVCFMT_LEFT);
    AddColumn(g_hPkgs, 1, L"État", 240, LVCFMT_LEFT);
    FillPkgList();

    g_hWU = Ctl(L"BUTTON", L"Lancer Windows Update en parallèle (fenêtre au premier plan)",
                WS_TABSTOP | BS_AUTOCHECKBOX, 0, IDC_WU);

    g_hGo = MkButton(L"GO", IDC_GO);

    for (HWND h = GetWindow(g_hMain, GW_CHILD); h; h = GetWindow(h, GW_HWNDNEXT))
        SendMessageW(h, WM_SETFONT, (WPARAM)g_fBody, TRUE);

    BuildPkgImages();
    Layout();
    RefreshAll();
}

/* ---- catalogue des logiciels (catalogue.json sur GitHub) ---- */

#define WM_CATALOGUE (WM_APP + 7)   /* lParam = texte du catalogue (char* à libérer) */
#define CATALOGUE_URL L"https://raw.githubusercontent.com/" UPDATE_REPO L"/main/catalogue.json"

static char *g_catPending;   /* catalogue reçu pendant une opération */

static BOOL CachePath(WCHAR *out)
{
    WCHAR base[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_COMMON_APPDATA, NULL, 0, base))) return FALSE;
    wnsprintfW(out, MAX_PATH, L"%s\\RRSL Launcher", base);
    CreateDirectoryW(out, NULL);
    StrCatBuffW(out, L"\\catalogue.json", MAX_PATH);
    return TRUE;
}

static char *ReadSmallFile(const WCHAR *path)
{
    char *buf = NULL;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    DWORD size = GetFileSize(h, NULL), rd = 0;
    if (size != INVALID_FILE_SIZE && size < 2 * 1024 * 1024) {
        buf = (char *)malloc(size + 1);
        if (buf && ReadFile(h, buf, size, &rd, NULL)) buf[rd] = 0;
        else { free(buf); buf = NULL; }
    }
    CloseHandle(h);
    return buf;
}

/* Au démarrage : dernier catalogue téléchargé, sinon celui intégré à l'exe */
static void LoadInitialCatalogue(void)
{
    WCHAR cache[MAX_PATH];
    char *txt = CachePath(cache) ? ReadSmallFile(cache) : NULL;
    if (txt && ParseCatalogue(txt, &g_pkgs, &g_pkgCount)) { g_catText = txt; return; }
    free(txt);
    if (ParseCatalogue(g_defaultCatalogue, &g_pkgs, &g_pkgCount)) g_catText = _strdup(g_defaultCatalogue);
}

static DWORD WINAPI CatalogueThread(LPVOID param)
{
    (void)param;
    Pkg *tmp;
    int n;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    char *txt = FetchText(CATALOGUE_URL);
    if (txt && ParseCatalogue(txt, &tmp, &n)) {
        FreePkgs(tmp, n);
        WCHAR cache[MAX_PATH];
        if (CachePath(cache)) WriteFileAll(cache, (const BYTE *)txt, (DWORD)strlen(txt));
        if (!PostMessageW(g_hMain, WM_CATALOGUE, 0, (LPARAM)txt)) free(txt);
    } else {
        free(txt);
    }
    CoUninitialize();
    return 0;
}

static BOOL ApplyCatalogue(char *txt)
{
    Pkg *np;
    int n;
    BOOL keep[MAX_PKGS];
    WCHAR st[128];

    if (g_catText && !strcmp(g_catText, txt)) { free(txt); return FALSE; }     /* rien de nouveau */
    if (!ParseCatalogue(txt, &np, &n)) { free(txt); return FALSE; }
    for (int i = 0; i < n; i++) {
        keep[i] = FALSE;
        for (int k = 0; k < g_pkgCount; k++)
            if (ListView_GetCheckState(g_hPkgs, k) && !lstrcmpiW(g_pkgs[k].name, np[i].name)) keep[i] = TRUE;
    }
    FreePkgs(g_pkgs, g_pkgCount);
    g_pkgs = np;
    g_pkgCount = n;
    free(g_catText);
    g_catText = txt;

    FillPkgList();
    BuildPkgImages();
    for (int i = 0; i < n; i++) ListView_SetCheckState(g_hPkgs, i, keep[i]);
    RefreshAll();
    Layout();
    wnsprintfW(st, 128, L"Catalogue des logiciels mis à jour (%d logiciels)", n);
    SetStatus(st);
    StartIconDownload();
    return TRUE;
}

/* ---- logos des logiciels à installer ---- */

#define WM_ICONS (WM_APP + 8)

/* Fichier en cache du logo d'une adresse (ProgramData\RRSL Launcher\logos\xxxxxxxx.img) */
static BOOL IconCacheFile(const WCHAR *url, WCHAR *out)
{
    WCHAR base[MAX_PATH];
    unsigned h = 2166136261u;
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_COMMON_APPDATA, NULL, 0, base))) return FALSE;
    for (const WCHAR *c = url; *c; c++) { h ^= (unsigned)*c; h *= 16777619u; }
    wnsprintfW(out, MAX_PATH, L"%s\\RRSL Launcher", base);
    CreateDirectoryW(out, NULL);
    StrCatBuffW(out, L"\\logos", MAX_PATH);
    CreateDirectoryW(out, NULL);
    {
        WCHAR name[32];
        wnsprintfW(name, 32, L"\\%08x.img", h);
        StrCatBuffW(out, name, MAX_PATH);
    }
    return TRUE;
}

static BOOL IconCacheFresh(const WCHAR *file)
{
    WIN32_FILE_ATTRIBUTE_DATA fa;
    FILETIME now;
    ULARGE_INTEGER a, b;
    if (!GetFileAttributesExW(file, GetFileExInfoStandard, &fa) || (fa.nFileSizeLow == 0 && fa.nFileSizeHigh == 0))
        return FALSE;
    GetSystemTimeAsFileTime(&now);
    a.LowPart = fa.ftLastWriteTime.dwLowDateTime; a.HighPart = fa.ftLastWriteTime.dwHighDateTime;
    b.LowPart = now.dwLowDateTime; b.HighPart = now.dwHighDateTime;
    return b.QuadPart - a.QuadPart < 30ULL * 24 * 3600 * 10000000ULL;   /* rafraîchi tous les 30 jours */
}

typedef struct { int n; WCHAR *urls[MAX_PKGS]; } IconJob;

static DWORD WINAPI IconThread(LPVOID param)
{
    IconJob *job = (IconJob *)param;
    BOOL any = FALSE;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    for (int i = 0; i < job->n; i++) {
        WCHAR file[MAX_PATH], tmp[MAX_PATH];
        if (!IconCacheFile(job->urls[i], file) || IconCacheFresh(file)) continue;
        wnsprintfW(tmp, MAX_PATH, L"%s.tmp", file);
        if (Download(job->urls[i], tmp)) {
            WIN32_FILE_ATTRIBUTE_DATA fa;
            if (GetFileAttributesExW(tmp, GetFileExInfoStandard, &fa) && fa.nFileSizeHigh == 0 &&
                fa.nFileSizeLow > 32 && fa.nFileSizeLow < 2 * 1024 * 1024 &&
                MoveFileExW(tmp, file, MOVEFILE_REPLACE_EXISTING))
                any = TRUE;
        }
        DeleteFileW(tmp);
    }
    for (int i = 0; i < job->n; i++) free(job->urls[i]);
    free(job);
    if (any) PostMessageW(g_hMain, WM_ICONS, 0, 0);
    CoUninitialize();
    return 0;
}

static void StartIconDownload(void)
{
    IconJob *job = (IconJob *)calloc(1, sizeof(IconJob));
    if (!job) return;
    for (int i = 0; i < g_pkgCount && job->n < MAX_PKGS; i++) {
        if (!g_pkgs[i].iconUrl) continue;
        int dup = 0;
        for (int k = 0; k < job->n; k++) if (!lstrcmpW(job->urls[k], g_pkgs[i].iconUrl)) dup = 1;
        if (!dup && (job->urls[job->n] = _wcsdup(g_pkgs[i].iconUrl)) != NULL) job->n++;
    }
    HANDLE h = job->n ? CreateThread(NULL, 0, IconThread, job, 0, NULL) : NULL;
    if (h) CloseHandle(h);
    else { for (int i = 0; i < job->n; i++) free(job->urls[i]); free(job); }
}

/* ---- bouton « Vérifier les mises à jour » ---- */

#define WM_CHECK_DONE (WM_APP + 9)

typedef struct {
    char *catText;     /* catalogue lu (NULL si illisible) */
    int   exe;         /* résultat de FetchExeUpdate, ou 9 : non vérifié (version ASMI) */
    WCHAR tag[64];
} CheckResult;

static DWORD WINAPI ManualCheckThread(LPVOID param)
{
    (void)param;
    CheckResult *r = (CheckResult *)calloc(1, sizeof(CheckResult));
    Pkg *tmp;
    int n;
    if (!r) { PostMessageW(g_hMain, WM_CHECK_DONE, 0, 0); return 0; }
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    r->catText = FetchText(CATALOGUE_URL);
    if (r->catText && ParseCatalogue(r->catText, &tmp, &n)) {
        WCHAR cache[MAX_PATH];
        FreePkgs(tmp, n);
        if (CachePath(cache)) WriteFileAll(cache, (const BYTE *)r->catText, (DWORD)strlen(r->catText));
    } else {
        free(r->catText);
        r->catText = NULL;
    }
#ifdef NO_AUTO_UPDATE
    r->exe = 9;
#else
    r->exe = FetchExeUpdate(r->tag, 64);
#endif
    CoUninitialize();
    if (!PostMessageW(g_hMain, WM_CHECK_DONE, 0, (LPARAM)r)) { free(r->catText); free(r); }
    return 0;
}

static void StartManualCheck(void)
{
    if (g_checking || g_busy) return;
    g_checking = TRUE;
    SetWindowTextW(g_hCheckUpd, L"Vérification…");
    UpdateLabels();
    SetStatus(L"Vérification des mises à jour sur GitHub…");
    HANDLE h = CreateThread(NULL, 0, ManualCheckThread, NULL, 0, NULL);
    if (h) CloseHandle(h);
    else { g_checking = FALSE; SetWindowTextW(g_hCheckUpd, L"Vérifier les mises à jour"); UpdateLabels(); }
}

static void SwapAndRestartNow(void);

static void OnCheckDone(CheckResult *r)
{
    WCHAR msg[1024] = L"", line[256];
    BOOL catChanged = FALSE, catOk = FALSE;

    g_checking = FALSE;
    SetWindowTextW(g_hCheckUpd, L"Vérifier les mises à jour");
    UpdateLabels();
    if (!r) { SetStatus(L"Vérification impossible"); return; }

    if (r->catText) {
        char *c = r->catText;
        catOk = TRUE;
        r->catText = NULL;
        catChanged = g_busy ? FALSE : ApplyCatalogue(c);
        if (g_busy) { free(g_catPending); g_catPending = c; }
        wnsprintfW(line, 256, catChanged ? L"Liste des logiciels : mise à jour (%d logiciels).\n\n"
                                         : L"Liste des logiciels : à jour (%d logiciels).\n\n", g_pkgCount);
    } else {
        lstrcpynW(line, L"Liste des logiciels : GitHub injoignable, la liste actuelle est conservée.\n\n", 256);
    }
    StrCatBuffW(msg, line, 1024);

    switch (r->exe) {
    case 9:
        wnsprintfW(line, 256, L"Launcher : version %s (version interne, l'exe ne se met pas à jour depuis GitHub).",
                   APP_VERSION);
        break;
    case 0:
        wnsprintfW(line, 256, L"Launcher : à jour (version %s).", APP_VERSION);
        break;
    case 1:
        wnsprintfW(line, 256, L"Launcher : nouvelle version %s disponible (vous avez la %s).", r->tag, APP_VERSION);
        break;
    case -2:
        wnsprintfW(line, 256, L"Launcher : la version %s existe mais son téléchargement a échoué.", r->tag);
        break;
    default:
        lstrcpynW(line, catOk ? L"Launcher : aucune version publiée sur GitHub pour l'instant (version actuelle conservée)."
                              : L"Launcher : GitHub injoignable.", 256);
        break;
    }
    StrCatBuffW(msg, line, 1024);

    if (r->exe == 1) {
        lstrcpynW(g_updVersion, r->tag, 32);
        g_updPending = TRUE;
        StrCatBuffW(msg, g_busy ? L"\n\nElle sera installée à la fin de l'opération en cours."
                                : L"\n\nInstaller maintenant ? Le launcher va redémarrer.", 1024);
        if (!g_busy && MessageBoxW(g_hMain, msg, L"Mises à jour", MB_YESNO | MB_ICONQUESTION) == IDYES) {
            free(r);
            SwapAndRestartNow();
            return;
        }
        if (!g_busy) SetStatus(L"Nouvelle version téléchargée : elle s'installera à la fermeture du launcher");
    } else {
        MessageBoxW(g_hMain, msg, L"Mises à jour", MB_ICONINFORMATION);
        if (!catChanged) SetStatus(L"Vérification terminée");
    }
    free(r);
}

static void StartCatalogueCheck(void)
{
    HANDLE h = CreateThread(NULL, 0, CatalogueThread, NULL, 0, NULL);
    if (h) CloseHandle(h);
}

static void SwapAndRestartNow(void)
{
    WCHAR st[200];
    wnsprintfW(st, 200, L"Mise à jour vers la version %s…", g_updVersion);
    SetStatus(st);
    UpdateWindow(g_hMain);
    if (SwapExecutable(TRUE)) {
        g_updPending = FALSE;
        DestroyWindow(g_hMain);
    } else {
        SetStatus(L"Mise à jour impossible : le fichier du launcher n'a pas pu être remplacé");
    }
}

static void TryApplyUpdate(BOOL force)
{
    WCHAR st[200];
    if (!g_updPending || !g_updPath[0]) return;
    if (g_busy || (!force && (CountChecked() || CountPkgs()))) {
        wnsprintfW(st, 200, L"Nouvelle version %s téléchargée : elle s'installera après l'opération ou à la fermeture",
                   g_updVersion);
        SetStatus(st);
        return;
    }
    wnsprintfW(st, 200, L"Mise à jour vers la version %s…", g_updVersion);
    SetStatus(st);
    UpdateWindow(g_hMain);
    if (SwapExecutable(TRUE)) {
        g_updPending = FALSE;
        DestroyWindow(g_hMain);
    } else {
        SetStatus(L"Mise à jour impossible : le fichier du launcher n'a pas pu être remplacé");
    }
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        g_hMain = hwnd;
        CreateUi();
        return 0;

    case WM_SIZE:
        if (g_hGo) Layout();
        return 0;

    case WM_GETMINMAXINFO: {
        MINMAXINFO *mi = (MINMAXINFO *)lp;
        mi->ptMinTrackSize.x = S(1040);
        mi->ptMinTrackSize.y = S(740);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        Paint(hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_DRAWITEM: {
        const DRAWITEMSTRUCT *d = (const DRAWITEMSTRUCT *)lp;
        if (d->CtlType == ODT_BUTTON) { DrawButton(d); return TRUE; }
        break;
    }

    case WM_CTLCOLOREDIT:
        if ((HWND)lp == g_hSearch) {
            SetBkColor((HDC)wp, COL_FIELD);
            SetTextColor((HDC)wp, COL_TEXT);
            return (LRESULT)g_brField;
        }
        break;

    case WM_CTLCOLORSTATIC:
        if ((HWND)lp == g_hSearch) {   /* champ désactivé pendant GO */
            SetBkColor((HDC)wp, COL_FIELD);
            SetTextColor((HDC)wp, COL_TEXT2);
            return (LRESULT)g_brField;
        }
        SetBkColor((HDC)wp, COL_CARD);
        SetTextColor((HDC)wp, COL_TEXT);
        return (LRESULT)g_brCard;

    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_REFRESH: if (!g_busy) RefreshAll(); break;
        case IDC_CHECKUPD: StartManualCheck(); break;
        case IDC_GO:      DoGo(); break;
        case IDC_SEARCH:
            if (HIWORD(wp) == EN_CHANGE) PopulateApps();
            if (HIWORD(wp) == EN_SETFOCUS || HIWORD(wp) == EN_KILLFOCUS) {
                g_focusSearch = HIWORD(wp) == EN_SETFOCUS;
                InvalidateRect(hwnd, &g_rcSearchField, FALSE);
            }
            break;
        }
        return 0;

    case WM_NOTIFY: {
        NMHDR *nh = (NMHDR *)lp;
        if (nh->code == NM_CUSTOMDRAW && (nh->idFrom == IDC_LIST_APPS || nh->idFrom == IDC_LIST_PKGS))
            return ListCustomDraw((NMLVCUSTOMDRAW *)lp, nh->idFrom == IDC_LIST_APPS);
        if (nh->code == LVN_ITEMCHANGED) {
            NMLISTVIEW *lv = (NMLISTVIEW *)lp;
            if (!(lv->uChanged & LVIF_STATE) || !((lv->uNewState ^ lv->uOldState) & LVIS_STATEIMAGEMASK))
                return 0;
            if (nh->idFrom == IDC_LIST_APPS && !g_populating && lv->lParam >= 0 && lv->lParam < g_appCount) {
                g_apps[lv->lParam].checked = ((lv->uNewState & LVIS_STATEIMAGEMASK) >> 12) == 2;
                ListView_RedrawItems(g_hApps, lv->iItem, lv->iItem);
            }
            if (!g_populating) UpdateLabels();
        } else if (nh->idFrom == IDC_LIST_APPS && nh->code == LVN_COLUMNCLICK) {
            NMLISTVIEW *lv = (NMLISTVIEW *)lp;
            if (lv->iSubItem == g_sortCol) g_sortDesc = !g_sortDesc;
            else { g_sortCol = lv->iSubItem; g_sortDesc = FALSE; }
            ListView_SortItems(g_hApps, CompareApps, (LPARAM)(g_sortCol | (g_sortDesc ? 0x100 : 0)));
        } else if (nh->code == NM_DBLCLK && !g_busy &&
                   (nh->idFrom == IDC_LIST_APPS || nh->idFrom == IDC_LIST_PKGS)) {
            NMITEMACTIVATE *ia = (NMITEMACTIVATE *)lp;
            if (ia->iItem >= 0)
                ListView_SetCheckState(nh->hwndFrom, ia->iItem, !ListView_GetCheckState(nh->hwndFrom, ia->iItem));
        }
        return 0;
    }

    case WM_STATUS:
        SetStatus((const WCHAR *)lp);
        free((void *)lp);
        return 0;

    case WM_APP_STATE:
        if ((int)wp >= 0 && (int)wp < g_appCount) {
            g_apps[wp].state = (int)lp;
            SetAppRow((int)wp);
        }
        return 0;

    case WM_PKG_STATE:
        if ((int)wp >= 0 && (int)wp < PKG_COUNT) {
            g_pkgs[wp].state = (int)lp;
            RefreshPkgs();
        }
        return 0;

    case WM_PROGRESS:
        g_progPos = (int)wp;
        InvalidateRect(hwnd, &g_rcFooter, FALSE);
        return 0;

    case WM_JOB_DONE: {
        WCHAR *sum = (WCHAR *)lp;
        g_busy = FALSE;
        g_pendingWU = FALSE;
        UpdateLabels();
        SetStatus(L"Terminé");
        if (sum) {
            MessageBoxW(hwnd, sum, L"RRSL Launcher — terminé", MB_ICONINFORMATION);
            free(sum);
        }
        for (int i = 0; i < PKG_COUNT; i++) {
            if (g_pkgs[i].state == PS_OK) ListView_SetCheckState(g_hPkgs, i, FALSE);
            if (g_pkgs[i].state != PS_FAILED) g_pkgs[i].state = PS_NONE;
        }
        g_progPos = 0;
        g_progMax = 0;
        RefreshAll();   /* les logiciels désinstallés disparaissent de la liste */
        if (g_catPending) { char *c = g_catPending; g_catPending = NULL; ApplyCatalogue(c); }
        TryApplyUpdate(TRUE);
        return 0;
    }

    case WM_CHECK_DONE:
        OnCheckDone((CheckResult *)lp);
        return 0;

    case WM_ICONS:
        BuildPkgImages();
        InvalidateRect(g_hPkgs, NULL, FALSE);
        return 0;

    case WM_CATALOGUE:
        if (g_busy) { free(g_catPending); g_catPending = (char *)lp; }
        else ApplyCatalogue((char *)lp);
        return 0;

    case WM_UPDATE_READY: {
        WCHAR *v = (WCHAR *)lp;
        lstrcpynW(g_updVersion, v ? v : L"", 32);
        free(v);
        g_updPending = TRUE;
        TryApplyUpdate(FALSE);
        return 0;
    }

    case WM_CLOSE:
        if (g_busy && MessageBoxW(hwnd, L"Une opération est en cours. Quitter quand même ?",
                                  L"RRSL Launcher", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
            return 0;
        if (g_updPending) SwapExecutable(FALSE);   /* la nouvelle version servira au prochain lancement */
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR cmdLine, int show)
{
    (void)hPrev; (void)cmdLine;
    g_hInst = hInst;

    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    GdipStartupInput gsi = { 1, NULL, FALSE, FALSE };
    GdiplusStartup(&g_gdip, &gsi, NULL);

    WCHAR tmp[MAX_PATH];
    if (!GetTempPathW(MAX_PATH, tmp)) lstrcpynW(tmp, L"C:\\Windows\\Temp\\", MAX_PATH);
    wnsprintfW(g_tmpDir, MAX_PATH, L"%sLauncherDL", tmp);

    DWORD cn = 64;
    if (!GetComputerNameW(g_computer, &cn)) lstrcpynW(g_computer, L"?", 64);

    HDC dc = GetDC(NULL);
    if (dc) { g_dpi = GetDeviceCaps(dc, LOGPIXELSX); ReleaseDC(NULL, dc); }
    if (g_dpi < 96) g_dpi = 96;

    g_appIcon = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, S(44), S(44), 0);
    LoadInitialCatalogue();

    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(1));
    wc.hIconSm = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                   GetSystemMetrics(SM_CYSMICON), 0);
    wc.hbrBackground = NULL;
    wc.lpszClassName = L"RRSLLauncherWindow";
    if (!RegisterClassExW(&wc)) return 1;

    /* taille initiale adaptée à l'écran */
    RECT wa;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int ww = S(1240), wh = S(820);
    if (ww > wa.right - wa.left) ww = wa.right - wa.left;
    if (wh > wa.bottom - wa.top) wh = wa.bottom - wa.top;

    HWND hwnd = CreateWindowExW(WS_EX_CONTROLPARENT, wc.lpszClassName, L"RRSL Launcher",
                                WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                wa.left + (wa.right - wa.left - ww) / 2, wa.top + (wa.bottom - wa.top - wh) / 2,
                                ww, wh, NULL, NULL, hInst, NULL);
    if (!hwnd) return 1;

    /* barre de titre assortie au bandeau (Windows 11, ignoré ailleurs) */
    COLORREF cap = COL_HEAD1, capText = RGB(255, 255, 255);
    int corner = 2;   /* DWMWCP_ROUND */
    DwmSetWindowAttribute(hwnd, 35 /* DWMWA_CAPTION_COLOR */, &cap, sizeof(cap));
    DwmSetWindowAttribute(hwnd, 36 /* DWMWA_TEXT_COLOR */, &capText, sizeof(capText));
    DwmSetWindowAttribute(hwnd, 34 /* DWMWA_BORDER_COLOR */, &cap, sizeof(cap));
    DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &corner, sizeof(corner));

    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);

    StartCatalogueCheck();
    StartIconDownload();

    {   /* nettoyage d'une ancienne version, puis recherche d'une mise à jour */
        HANDLE h = CreateThread(NULL, 0, CleanupOldThread, NULL, 0, NULL);
        if (h) CloseHandle(h);
        WCHAR self[MAX_PATH], upd[MAX_PATH];
        SelfPath(self, NULL);
        wnsprintfW(upd, MAX_PATH, L"%s.update", self);
        DeleteFileW(upd);
        if (StrStrIW(GetCommandLineW(), L"--updated")) {
            WCHAR st[128];
            wnsprintfW(st, 128, L"RRSL Launcher mis à jour en version %s", APP_VERSION);
            SetStatus(st);
        }
        StartUpdateCheck();
    }

    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        if (m.message == WM_KEYDOWN && m.wParam == VK_F5 && !g_busy) {
            RefreshAll();
            continue;
        }
        if (IsDialogMessageW(hwnd, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 0;
}
