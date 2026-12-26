#include <gtk/gtk.h>
#include <sys/utsname.h>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#define MAX_LISTE 128

typedef enum {
    DIL_EN_US = 0,
    DIL_TR_TR = 1,
    DIL_DE_DE = 2,
    DIL_FR_FR = 3,
    DIL_ES_ES = 4
} DilKodu;

typedef struct {
    GtkWidget *window;
    GtkWidget *sol_cerceve;
    GtkWidget *sag_cerceve;
    GtkWidget *lbl_baslik;
    GtkWidget *lbl_durum;
    GtkWidget *lbl_secili;
    GtkWidget *btn_calistir;
    GtkWidget *btn_kisayol;
    GtkWidget *btn_sil;
    GtkWidget *btn_yenile;
    GtkWidget *btn_kur;
    GtkListStore *liste_store;
    GtkWidget *liste_view;
    char exe_listesi[MAX_LISTE][1024];
    int liste_sayisi;
    char secili_yol[1024];
    char mimari[128];
    int son_bit;
    gboolean dosya_gecerli;
    gboolean arm_mi;
    gboolean wine_var;
    gboolean box86_var;
    gboolean box64_var;
    DilKodu dil;
} AppState;

static gboolean komutu_bul(const char *komut) {
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "command -v %s >/dev/null 2>&1", komut);
    return (system(cmd) == 0);
}

static void kucuk_harf_kopya(const char *kaynak, char *hedef, size_t boyut) {
    size_t i = 0;
    while (kaynak[i] && i + 1 < boyut) {
        hedef[i] = (char)tolower((unsigned char)kaynak[i]);
        i++;
    }
    hedef[i] = '\0';
}

static gboolean uzanti_exe_mi(const char *yol) {
    size_t len = strlen(yol);
    if (len < 4) return FALSE;
    const char *uzanti = yol + len - 4;
    return (tolower((unsigned char)uzanti[0]) == '.' &&
            tolower((unsigned char)uzanti[1]) == 'e' &&
            tolower((unsigned char)uzanti[2]) == 'x' &&
            tolower((unsigned char)uzanti[3]) == 'e');
}

static int exe_bit_sayisi(const char *yol) {
    FILE *fp = fopen(yol, "rb");
    if (!fp) return 0;

    unsigned char dos_header[64];
    if (fread(dos_header, 1, sizeof(dos_header), fp) != sizeof(dos_header)) {
        fclose(fp);
        return 0;
    }
    if (dos_header[0] != 'M' || dos_header[1] != 'Z') {
        fclose(fp);
        return 0;
    }

    long pe_offset = (long)(dos_header[60] |
                           (dos_header[61] << 8) |
                           (dos_header[62] << 16) |
                           (dos_header[63] << 24));
    if (pe_offset <= 0 || fseek(fp, pe_offset, SEEK_SET) != 0) {
        fclose(fp);
        return 0;
    }

    unsigned char pe_header[6];
    if (fread(pe_header, 1, sizeof(pe_header), fp) != sizeof(pe_header)) {
        fclose(fp);
        return 0;
    }
    fclose(fp);

    if (pe_header[0] != 'P' || pe_header[1] != 'E' || pe_header[2] != 0 || pe_header[3] != 0) {
        return 0;
    }

    unsigned short machine = (unsigned short)(pe_header[4] | (pe_header[5] << 8));
    if (machine == 0x014c) return 32;
    if (machine == 0x8664) return 64;
    return 0;
}

static const char *dosya_adi_al(const char *yol) {
    const char *slash = strrchr(yol, '/');
    return slash ? (slash + 1) : yol;
}

static gboolean ayar_klasoru_hazirla(char *ayar_dizini, size_t boyut) {
    const char *home = getenv("HOME");
    if (!home) return FALSE;

    char config_dir[1024];
    snprintf(config_dir, sizeof(config_dir), "%s/.config", home);
    mkdir(config_dir, 0755);

    snprintf(ayar_dizini, boyut, "%s/.config/roset7", home);
    mkdir(ayar_dizini, 0755);
    return TRUE;
}

static void dili_kaydet(DilKodu dil) {
    char ayar_dizini[1024];
    if (!ayar_klasoru_hazirla(ayar_dizini, sizeof(ayar_dizini))) return;

    char dosya_yolu[1100];
    snprintf(dosya_yolu, sizeof(dosya_yolu), "%s/settings.conf", ayar_dizini);

    FILE *fp = fopen(dosya_yolu, "w");
    if (!fp) return;
    fprintf(fp, "lang=%d\n", (int)dil);
    fclose(fp);
}

static DilKodu dili_yukle(void) {
    char ayar_dizini[1024];
    if (!ayar_klasoru_hazirla(ayar_dizini, sizeof(ayar_dizini))) return DIL_EN_US;

    char dosya_yolu[1100];
    snprintf(dosya_yolu, sizeof(dosya_yolu), "%s/settings.conf", ayar_dizini);

    FILE *fp = fopen(dosya_yolu, "r");
    if (!fp) return DIL_EN_US;

    int val = 0;
    if (fscanf(fp, "lang=%d", &val) == 1) {
        fclose(fp);
        if (val >= DIL_EN_US && val <= DIL_ES_ES) {
            return (DilKodu)val;
        }
        return DIL_EN_US;
    }

    fclose(fp);
    return DIL_EN_US;
}

static void listeyi_kaydet(AppState *st) {
    char ayar_dizini[1024];
    if (!ayar_klasoru_hazirla(ayar_dizini, sizeof(ayar_dizini))) return;

    char dosya_yolu[1100];
    snprintf(dosya_yolu, sizeof(dosya_yolu), "%s/apps.list", ayar_dizini);

    FILE *fp = fopen(dosya_yolu, "w");
    if (!fp) return;

    for (int i = 0; i < st->liste_sayisi; i++) {
        fprintf(fp, "%s\n", st->exe_listesi[i]);
    }
    fclose(fp);
}

/* Bir dizin icinde (derinlik en fazla 3) hedef .exe adini arar */
static gboolean dizinde_exe_ara(const char *dizin, const char *hedef_kucuk, int derinlik, char *bulunan, size_t boyut) {
    if (derinlik > 3) return FALSE;

    DIR *dir = opendir(dizin);
    if (!dir) return FALSE;

    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }

        char tam_yol[2048];
        snprintf(tam_yol, sizeof(tam_yol), "%s/%s", dizin, ent->d_name);

        struct stat st;
        if (stat(tam_yol, &st) != 0) continue;

        if (S_ISREG(st.st_mode)) {
            char ad_kucuk[512];
            kucuk_harf_kopya(ent->d_name, ad_kucuk, sizeof(ad_kucuk));
            if (strcmp(ad_kucuk, hedef_kucuk) == 0) {
                snprintf(bulunan, boyut, "%s", tam_yol);
                closedir(dir);
                return TRUE;
            }
        } else if (S_ISDIR(st.st_mode)) {
            if (dizinde_exe_ara(tam_yol, hedef_kucuk, derinlik + 1, bulunan, boyut)) {
                closedir(dir);
                return TRUE;
            }
        }
    }

    closedir(dir);
    return FALSE;
}

/* Kurulum dosyasina gore ~/.wine/drive_c icinde kurulu .exe arar */
static gboolean kurulu_uygulama_bul(const char *kaynak_exe, char *bulunan_exe, size_t boyut) {
    const char *home = getenv("HOME");
    if (!home) return FALSE;

    char base_ad[512];
    kucuk_harf_kopya(dosya_adi_al(kaynak_exe), base_ad, sizeof(base_ad));

    const char *aday_exe[8] = { NULL };
    int aday_sayisi = 0;

    if (strstr(base_ad, "npp") != NULL || strstr(base_ad, "notepad") != NULL) {
        aday_exe[aday_sayisi++] = "notepad++.exe";
    }

    char kok[512];
    snprintf(kok, sizeof(kok), "%s", base_ad);
    char *nokta = strstr(kok, ".exe");
    if (nokta) *nokta = '\0';

    char *ilk_ayirici = kok;
    while (*ilk_ayirici) {
        if (*ilk_ayirici == '.' || *ilk_ayirici == '-' || *ilk_ayirici == '_') {
            *ilk_ayirici = '\0';
            break;
        }
        ilk_ayirici++;
    }

    char tahmin_exe[516];
    if (strlen(kok) >= 2 && strcmp(kok, "npp") != 0) {
        snprintf(tahmin_exe, sizeof(tahmin_exe), "%s.exe", kok);
        aday_exe[aday_sayisi++] = tahmin_exe;
    }

    const char *prog_dirs[2];
    char dir1[1024], dir2[1024];
    snprintf(dir1, sizeof(dir1), "%s/.wine/drive_c/Program Files", home);
    snprintf(dir2, sizeof(dir2), "%s/.wine/drive_c/Program Files (x86)", home);
    prog_dirs[0] = dir1;
    prog_dirs[1] = dir2;

    for (int d = 0; d < 2; d++) {
        for (int i = 0; i < aday_sayisi; i++) {
            if (dizinde_exe_ara(prog_dirs[d], aday_exe[i], 0, bulunan_exe, boyut)) {
                return TRUE;
            }
        }
    }

    return FALSE;
}

/* Kurulu .exe yolundan Program Files altindaki uygulama kok klasorunu bulur */
static gboolean uygulama_kok_klasoru_bul(const char *kurulu_exe, char *kok_klasor, size_t boyut) {
    const char *home = getenv("HOME");
    if (!home || !kurulu_exe || kurulu_exe[0] == '\0') return FALSE;

    char pf64[1024], pf86[1024];
    snprintf(pf64, sizeof(pf64), "%s/.wine/drive_c/Program Files/", home);
    snprintf(pf86, sizeof(pf86), "%s/.wine/drive_c/Program Files (x86)/", home);

    const char *taban = NULL;
    const char *kalan = NULL;

    if (strncmp(kurulu_exe, pf64, strlen(pf64)) == 0) {
        taban = pf64;
        kalan = kurulu_exe + strlen(pf64);
    } else if (strncmp(kurulu_exe, pf86, strlen(pf86)) == 0) {
        taban = pf86;
        kalan = kurulu_exe + strlen(pf86);
    } else {
        return FALSE;
    }

    const char *slash = strchr(kalan, '/');
    if (!slash || slash == kalan) {
        return FALSE;
    }

    size_t klasor_uzunluk = (size_t)(slash - kalan);
    if (klasor_uzunluk == 0 || klasor_uzunluk >= 256) return FALSE;

    char klasor_adi[256];
    memcpy(klasor_adi, kalan, klasor_uzunluk);
    klasor_adi[klasor_uzunluk] = '\0';

    if (strcmp(klasor_adi, ".") == 0 || strcmp(klasor_adi, "..") == 0) return FALSE;

    snprintf(kok_klasor, boyut, "%s%s", taban, klasor_adi);
    return (access(kok_klasor, F_OK) == 0);
}

static void bilgi_uyarisi_goster(GtkWidget *parent, GtkMessageType tip, const char *baslik, const char *detay) {
    GtkWidget *dialog = gtk_message_dialog_new(
        GTK_WINDOW(parent),
        GTK_DIALOG_MODAL,
        tip,
        GTK_BUTTONS_OK,
        "%s",
        baslik
    );
    if (detay && detay[0] != '\0') {
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s", detay);
    }
    gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
}

/* istenen_veya_sessiz = TRUE ise butonla acikca cagrilir, FALSE ise otomatik kontrol modundadir */
static gboolean masaustu_kisayolu_olustur(AppState *st, const char *hedef_exe, int bit, gboolean manuel_istek) {
    const char *home = getenv("HOME");
    if (!home || !hedef_exe || hedef_exe[0] == '\0') return FALSE;

    const char *exe_adi = dosya_adi_al(hedef_exe);
    char kisa_ad[256];
    snprintf(kisa_ad, sizeof(kisa_ad), "%s", exe_adi);
    char *uzanti = strstr(kisa_ad, ".exe");
    if (!uzanti) uzanti = strstr(kisa_ad, ".EXE");
    if (uzanti) *uzanti = '\0';

    char desktop_dizini[1024];
    snprintf(desktop_dizini, sizeof(desktop_dizini), "%s/Desktop", home);

    char desktop_dosyasi[1300];
    snprintf(desktop_dosyasi, sizeof(desktop_dosyasi), "%s/%s.desktop", desktop_dizini, kisa_ad);

    if (access(desktop_dosyasi, F_OK) == 0) {
        if (manuel_istek) {
            const char *mevcut_msg = "A desktop shortcut already exists.";
            if (st->dil == DIL_TR_TR) mevcut_msg = "Zaten bir masaustu kisayolu var.";
            else if (st->dil == DIL_DE_DE) mevcut_msg = "Es existiert bereits eine Desktop-Verknuepfung.";
            else if (st->dil == DIL_FR_FR) mevcut_msg = "Un raccourci bureau existe deja.";
            else if (st->dil == DIL_ES_ES) mevcut_msg = "Ya existe un acceso directo en el escritorio.";

            bilgi_uyarisi_goster(st->window, GTK_MESSAGE_INFO, mevcut_msg, desktop_dosyasi);
        }
        return FALSE;
    }

    if (!manuel_istek) {
        char lnk_dizini[1024];
        snprintf(lnk_dizini, sizeof(lnk_dizini), "%s/.wine/drive_c/users/%s/Desktop",
                 home, g_get_user_name());

        DIR *dir = opendir(lnk_dizini);
        gboolean wine_kisayolu_var = FALSE;
        if (dir) {
            struct dirent *ent;
            while ((ent = readdir(dir)) != NULL) {
                if (strstr(ent->d_name, ".lnk") != NULL || strstr(ent->d_name, ".desktop") != NULL) {
                    wine_kisayolu_var = TRUE;
                    break;
                }
            }
            closedir(dir);
        }

        if (!wine_kisayolu_var) return FALSE;
    }

    mkdir(desktop_dizini, 0755);

    gchar *quoted_exe = g_shell_quote(hedef_exe);
    char exec_komutu[3000];
    if (st->arm_mi) {
        if (bit == 64) {
            snprintf(exec_komutu, sizeof(exec_komutu), "box64 wine64 %s", quoted_exe);
        } else {
            snprintf(exec_komutu, sizeof(exec_komutu), "box86 wine %s", quoted_exe);
        }
    } else {
        snprintf(exec_komutu, sizeof(exec_komutu), "wine %s", quoted_exe);
    }
    g_free(quoted_exe);

    FILE *fp = fopen(desktop_dosyasi, "w");
    if (!fp) return FALSE;

    fprintf(fp,
            "[Desktop Entry]\n"
            "Type=Application\n"
            "Name=%s\n"
            "Exec=%s\n"
            "Terminal=false\n"
            "Categories=Utility;Wine;\n",
            kisa_ad, exec_komutu);
    fclose(fp);

    chmod(desktop_dosyasi, 0755);

    char trust_cmd[1600];
    snprintf(trust_cmd, sizeof(trust_cmd),
             "gio set \"%s\" metadata::trusted true >/dev/null 2>&1",
             desktop_dosyasi);
    int ret = system(trust_cmd);
    (void)ret;

    if (manuel_istek) {
        const char *olustu_msg = "Desktop shortcut created.";
        if (st->dil == DIL_TR_TR) olustu_msg = "Masaustu kisayolu olusturuldu.";
        else if (st->dil == DIL_DE_DE) olustu_msg = "Desktop-Verknuepfung erstellt.";
        else if (st->dil == DIL_FR_FR) olustu_msg = "Raccourci bureau cree.";
        else if (st->dil == DIL_ES_ES) olustu_msg = "Acceso directo de escritorio creado.";

        bilgi_uyarisi_goster(st->window, GTK_MESSAGE_INFO, olustu_msg, desktop_dosyasi);
    }

    return TRUE;
}

static void arayuz_metinlerini_uygula(AppState *st) {
    st->wine_var = komutu_bul("wine");
    st->box86_var = komutu_bul("box86");
    st->box64_var = komutu_bul("box64");

    const char *sol_baslik = "Drag & Drop .exe List";
    const char *sag_baslik = "System & Tool Status";
    const char *drop_bos = "Drag and drop .exe files here to add them to the list.\n(e.g., Notepad++ installer)";
    const char *drop_gecersiz = "Please drop a valid .exe file.";
    const char *calistir_lbl = "Run Selected .exe";
    const char *kisayol_lbl = "Create Desktop Shortcut";
    const char *sil_lbl = "Remove & Uninstall";
    const char *yenile_lbl = "Refresh Status";
    const char *kur_lbl = "Install Missing Tools";
    const char *bulundu_lbl = "Found";
    const char *yuklu_degil_lbl = "Not installed";
    const char *box_gerekmez_lbl = "Not needed on x86_64";
    const char *mod_arm = "ARM (Box86/Box64 + Wine)";
    const char *mod_x86 = "x86 (Wine)";

    if (st->dil == DIL_TR_TR) {
        sol_baslik = ".exe Listesi (Surukle - Birak)";
        sag_baslik = "Sistem ve Arac Durumu";
        drop_bos = ".exe dosyalarini buraya surukleyip listeye ekleyin.\n(Orn: Notepad++ kurulum dosyasi)";
        drop_gecersiz = "Lutfen uzantisi .exe olan bir dosya birakin.";
        calistir_lbl = "Secili .exe Dosyasini Calistir";
        kisayol_lbl = "Masaustu Kisayolu Olustur";
        sil_lbl = "Listeden Sil ve Kaldir";
        yenile_lbl = "Durumu Yenile";
        kur_lbl = "Eksik Araclari Yukle";
        bulundu_lbl = "Bulundu";
        yuklu_degil_lbl = "Yuklu degil";
        box_gerekmez_lbl = "x86_64 sistemde gerekmez";
        mod_arm = "ARM (Box86/Box64 + Wine)";
        mod_x86 = "x86 (Wine)";
    } else if (st->dil == DIL_DE_DE) {
        sol_baslik = ".exe-Liste (Drag & Drop)";
        sag_baslik = "System- und Toolstatus";
        drop_bos = "Ziehen Sie .exe-Dateien hierher, um sie zur Liste hinzuzufuegen.";
        drop_gecersiz = "Bitte legen Sie eine gueltige .exe-Datei ab.";
        calistir_lbl = "Ausgewaehlte .exe starten";
        kisayol_lbl = "Desktop-Verknuepfung erstellen";
        sil_lbl = "Entfernen & Deinstallieren";
        yenile_lbl = "Status aktualisieren";
        kur_lbl = "Fehlende Tools installieren";
        bulundu_lbl = "Gefunden";
        yuklu_degil_lbl = "Nicht installiert";
        box_gerekmez_lbl = "Auf x86_64 nicht erforderlich";
        mod_arm = "ARM (Box86/Box64 + Wine)";
        mod_x86 = "x86 (Wine)";
    } else if (st->dil == DIL_FR_FR) {
        sol_baslik = "Liste .exe (Glisser-deposer)";
        sag_baslik = "Etat du systeme et des outils";
        drop_bos = "Glissez des fichiers .exe ici pour les ajouter a la liste.";
        drop_gecersiz = "Veuillez deposer un fichier .exe valide.";
        calistir_lbl = "Executer le .exe selectionne";
        kisayol_lbl = "Creer un raccourci bureau";
        sil_lbl = "Supprimer et desinstaller";
        yenile_lbl = "Actualiser l'etat";
        kur_lbl = "Installer les outils manquants";
        bulundu_lbl = "Trouve";
        yuklu_degil_lbl = "Non installe";
        box_gerekmez_lbl = "Inutile sur x86_64";
        mod_arm = "ARM (Box86/Box64 + Wine)";
        mod_x86 = "x86 (Wine)";
    } else if (st->dil == DIL_ES_ES) {
        sol_baslik = "Lista .exe (Arrastrar y soltar)";
        sag_baslik = "Estado del sistema y herramientas";
        drop_bos = "Arrastra archivos .exe aqui para agregarlos a la lista.";
        drop_gecersiz = "Suelta un archivo .exe valido.";
        calistir_lbl = "Ejecutar .exe seleccionado";
        kisayol_lbl = "Crear acceso directo en escritorio";
        sil_lbl = "Quitar y desinstalar";
        yenile_lbl = "Actualizar estado";
        kur_lbl = "Instalar herramientas faltantes";
        bulundu_lbl = "Encontrado";
        yuklu_degil_lbl = "No instalado";
        box_gerekmez_lbl = "No necesario en x86_64";
        mod_arm = "ARM (Box86/Box64 + Wine)";
        mod_x86 = "x86 (Wine)";
    }

    gtk_frame_set_label(GTK_FRAME(st->sol_cerceve), sol_baslik);
    gtk_frame_set_label(GTK_FRAME(st->sag_cerceve), sag_baslik);
    gtk_button_set_label(GTK_BUTTON(st->btn_calistir), calistir_lbl);
    gtk_button_set_label(GTK_BUTTON(st->btn_kisayol), kisayol_lbl);
    gtk_button_set_label(GTK_BUTTON(st->btn_sil), sil_lbl);
    gtk_button_set_label(GTK_BUTTON(st->btn_yenile), yenile_lbl);
    gtk_button_set_label(GTK_BUTTON(st->btn_kur), kur_lbl);

    char baslik_buf[256];
    snprintf(baslik_buf, sizeof(baslik_buf),
             "<b>%s:</b> %s\n<b>%s:</b> %s",
             st->dil == DIL_TR_TR ? "Mimari" : (st->dil == DIL_DE_DE ? "Architektur" : (st->dil == DIL_FR_FR ? "Architecture" : (st->dil == DIL_ES_ES ? "Arquitectura" : "Architecture"))),
             st->mimari,
             st->dil == DIL_TR_TR ? "Mod" : (st->dil == DIL_DE_DE ? "Modus" : (st->dil == DIL_FR_FR ? "Mode" : (st->dil == DIL_ES_ES ? "Modo" : "Mode"))),
             st->arm_mi ? mod_arm : mod_x86);
    gtk_label_set_markup(GTK_LABEL(st->lbl_baslik), baslik_buf);

    char durum_buf[512];
    if (st->arm_mi) {
        snprintf(durum_buf, sizeof(durum_buf),
                 "• Wine:  %s\n"
                 "• Box86: %s\n"
                 "• Box64: %s",
                 st->wine_var ? bulundu_lbl : yuklu_degil_lbl,
                 st->box86_var ? bulundu_lbl : yuklu_degil_lbl,
                 st->box64_var ? bulundu_lbl : yuklu_degil_lbl);
    } else {
        snprintf(durum_buf, sizeof(durum_buf),
                 "• Wine:  %s\n"
                 "• Box86/64: %s",
                 st->wine_var ? bulundu_lbl : yuklu_degil_lbl,
                 box_gerekmez_lbl);
    }
    gtk_label_set_text(GTK_LABEL(st->lbl_durum), durum_buf);

    if (st->dosya_gecerli && st->secili_yol[0] != '\0') {
        char kurulu_yol[2048];
        gboolean kurulu = kurulu_uygulama_bul(st->secili_yol, kurulu_yol, sizeof(kurulu_yol));
        const char *bit_metni = st->son_bit == 64 ? "64-bit" : (st->son_bit == 32 ? "32-bit" : "?");
        const char *calistirma_modu = st->arm_mi
            ? (st->son_bit == 64 ? "Box64 + Wine" : "Box86 + Wine")
            : "Wine";
        char bilgi[3200];
        if (st->dil == DIL_TR_TR) {
            snprintf(bilgi, sizeof(bilgi),
                     "Secili: %s\nMimari: %s | Mod: %s\nDurum: %s",
                     dosya_adi_al(st->secili_yol),
                     bit_metni,
                     calistirma_modu,
                     kurulu ? kurulu_yol : "Kurulu uygulama bulunamadi (kurulum acilacak)");
        } else {
            snprintf(bilgi, sizeof(bilgi),
                     "Selected: %s\nArch: %s | Mode: %s\nTarget: %s",
                     dosya_adi_al(st->secili_yol),
                     bit_metni,
                     calistirma_modu,
                     kurulu ? kurulu_yol : "Not installed yet (will run installer)");
        }
        gtk_label_set_text(GTK_LABEL(st->lbl_secili), bilgi);
    } else if (st->secili_yol[0] == '\0' && !st->dosya_gecerli) {
        gtk_label_set_text(GTK_LABEL(st->lbl_secili), drop_bos);
    } else {
        gtk_label_set_text(GTK_LABEL(st->lbl_secili), drop_gecersiz);
    }
}

static void eksik_araclari_yukle(AppState *st) {
    const char *soru = st->dil == DIL_TR_TR
        ? "Sistemde eksik bilesenler bulundu. Kurulum baslatilsin mi?"
        : "Missing components were detected. Start installation?";
    const char *alt_metin = st->dil == DIL_TR_TR
        ? (st->arm_mi ? "ARM sistem algilandi: Wine ve Box86/Box64 depolari hazirlanacak."
                      : "x86_64 sistem algilandi: Wine paket depolarindan kurulacak.")
        : (st->arm_mi ? "ARM detected: Wine and Box86/Box64 repositories will be prepared."
                      : "x86_64 detected: Wine will be installed from package repositories.");

    GtkWidget *dialog = gtk_message_dialog_new(
        GTK_WINDOW(st->window),
        GTK_DIALOG_MODAL,
        GTK_MESSAGE_QUESTION,
        GTK_BUTTONS_YES_NO,
        "%s",
        soru
    );
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s", alt_metin);

    gint yanit = gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);

    if (yanit == GTK_RESPONSE_YES) {
        const char *kurulum_komutu = st->arm_mi
            ? "x-terminal-emulator -e bash -c '"
              "echo \"Roset7 ARM kurulumu baslatiliyor...\"; "
              "sudo apt update && sudo apt install -y wine git cmake build-essential; "
              "if [ ! -d \"$HOME/box64\" ]; then git clone https://github.com/ptitSeb/box64 \"$HOME/box64\"; fi; "
              "if [ ! -d \"$HOME/box86\" ]; then git clone https://github.com/ptitSeb/box86 \"$HOME/box86\"; fi; "
              "echo \"Islem bitti. Kapatmak icin Enter tusuna basin.\"; read'"
            : "x-terminal-emulator -e bash -c '"
              "echo \"Roset7 Wine kurulumu baslatiliyor...\"; "
              "sudo apt update && sudo apt install -y wine; "
              "echo \"Islem bitti. Kapatmak icin Enter tusuna basin.\"; read'";

        int ret = system(kurulum_komutu);
        (void)ret;
        arayuz_metinlerini_uygula(st);
    }
}

static void on_ayarlar_tiklandi(GtkButton *button, gpointer user_data) {
    (void)button;
    AppState *st = (AppState *)user_data;

    const char *pencere_baslik = st->dil == DIL_TR_TR ? "Roset7 Ayarlar" : "Roset7 Settings";
    const char *dil_etiket = st->dil == DIL_TR_TR ? "Sistem / Arayuz Dili:" : "System / UI Language:";

    GtkWidget *ayar_pencere = gtk_dialog_new_with_buttons(
        pencere_baslik,
        GTK_WINDOW(st->window),
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        "_OK",
        GTK_RESPONSE_OK,
        NULL
    );
    gtk_window_set_default_size(GTK_WINDOW(ayar_pencere), 320, 140);

    GtkWidget *icerik = gtk_dialog_get_content_area(GTK_DIALOG(ayar_pencere));
    GtkWidget *kutu = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_container_set_border_width(GTK_CONTAINER(kutu), 16);
    gtk_container_add(GTK_CONTAINER(icerik), kutu);

    GtkWidget *lbl = gtk_label_new(dil_etiket);
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_box_pack_start(GTK_BOX(kutu), lbl, FALSE, FALSE, 0);

    GtkWidget *combo = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), "English (US)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), "Turkce (TR)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), "Deutsch (DE)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), "Francais (FR)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), "Espanol (ES)");
    gtk_combo_box_set_active(GTK_COMBO_BOX(combo), (gint)st->dil);
    gtk_box_pack_start(GTK_BOX(kutu), combo, FALSE, FALSE, 0);

    gtk_widget_show_all(ayar_pencere);
    gint res = gtk_dialog_run(GTK_DIALOG(ayar_pencere));
    if (res == GTK_RESPONSE_OK) {
        gint secim = gtk_combo_box_get_active(GTK_COMBO_BOX(combo));
        if (secim >= 0 && secim <= DIL_ES_ES) {
            st->dil = (DilKodu)secim;
            dili_kaydet(st->dil);
            arayuz_metinlerini_uygula(st);
        }
    }
    gtk_widget_destroy(ayar_pencere);
}

static void listeden_sec(AppState *st, const char *yol) {
    snprintf(st->secili_yol, sizeof(st->secili_yol), "%s", yol);
    st->son_bit = exe_bit_sayisi(yol);
    st->dosya_gecerli = TRUE;
    gtk_widget_set_sensitive(st->btn_calistir, TRUE);
    gtk_widget_set_sensitive(st->btn_kisayol, TRUE);
    gtk_widget_set_sensitive(st->btn_sil, TRUE);
    arayuz_metinlerini_uygula(st);
}

static void listeye_ekle_ve_sec(AppState *st, const char *yol, gboolean kaydet) {
    for (int i = 0; i < st->liste_sayisi; i++) {
        if (strcmp(st->exe_listesi[i], yol) == 0) {
            listeden_sec(st, yol);
            return;
        }
    }

    if (st->liste_sayisi >= MAX_LISTE) return;

    snprintf(st->exe_listesi[st->liste_sayisi], sizeof(st->exe_listesi[0]), "%s", yol);
    GtkTreeIter iter;
    gtk_list_store_append(st->liste_store, &iter);
    gtk_list_store_set(st->liste_store, &iter, 0, dosya_adi_al(yol), 1, yol, -1);

    GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(st->liste_view));
    gtk_tree_selection_select_iter(sel, &iter);
    st->liste_sayisi++;

    if (kaydet) {
        listeyi_kaydet(st);
    }

    listeden_sec(st, yol);
}

static void listeyi_yukle(AppState *st) {
    char ayar_dizini[1024];
    if (!ayar_klasoru_hazirla(ayar_dizini, sizeof(ayar_dizini))) return;

    char dosya_yolu[1100];
    snprintf(dosya_yolu, sizeof(dosya_yolu), "%s/apps.list", ayar_dizini);

    FILE *fp = fopen(dosya_yolu, "r");
    if (!fp) return;

    char satir[1024];
    while (fgets(satir, sizeof(satir), fp) != NULL) {
        size_t len = strlen(satir);
        while (len > 0 && (satir[len - 1] == '\n' || satir[len - 1] == '\r')) {
            satir[len - 1] = '\0';
            len--;
        }
        if (len == 0) continue;
        if (access(satir, F_OK) != 0) continue;
        if (!uzanti_exe_mi(satir)) continue;

        listeye_ekle_ve_sec(st, satir, FALSE);
    }
    fclose(fp);
}

static void on_liste_secim_degisti(GtkTreeSelection *selection, gpointer user_data) {
    AppState *st = (AppState *)user_data;
    GtkTreeModel *model;
    GtkTreeIter iter;

    if (gtk_tree_selection_get_selected(selection, &model, &iter)) {
        gchar *yol = NULL;
        gtk_tree_model_get(model, &iter, 1, &yol, -1);
        if (yol) {
            listeden_sec(st, yol);
            g_free(yol);
        }
    } else {
        st->secili_yol[0] = '\0';
        st->dosya_gecerli = FALSE;
        gtk_widget_set_sensitive(st->btn_calistir, FALSE);
        gtk_widget_set_sensitive(st->btn_kisayol, FALSE);
        gtk_widget_set_sensitive(st->btn_sil, FALSE);
        arayuz_metinlerini_uygula(st);
    }
}

static void on_kisayol_tiklandi(GtkButton *button, gpointer user_data) {
    (void)button;
    AppState *st = (AppState *)user_data;
    if (!st->dosya_gecerli || st->secili_yol[0] == '\0') return;

    char kurulu_yol[2048];
    if (!kurulu_uygulama_bul(st->secili_yol, kurulu_yol, sizeof(kurulu_yol))) {
        const char *kurulu_degil_msg = "Installed application not found yet.";
        const char *kurulu_degil_detay = "Run the installer first so the app is installed under Wine.";
        if (st->dil == DIL_TR_TR) {
            kurulu_degil_msg = "Kurulu uygulama henuz bulunamadi.";
            kurulu_degil_detay = "Once uygulamayi kurun ki Wine altinda kurulu .exe olussun.";
        } else if (st->dil == DIL_DE_DE) {
            kurulu_degil_msg = "Installierte Anwendung noch nicht gefunden.";
            kurulu_degil_detay = "Fuehren Sie zuerst die Installation aus.";
        } else if (st->dil == DIL_FR_FR) {
            kurulu_degil_msg = "Application installee introuvable pour le moment.";
            kurulu_degil_detay = "Lancez d'abord l'installation sous Wine.";
        } else if (st->dil == DIL_ES_ES) {
            kurulu_degil_msg = "Aun no se encontro una aplicacion instalada.";
            kurulu_degil_detay = "Ejecute primero el instalador en Wine.";
        }

        bilgi_uyarisi_goster(st->window, GTK_MESSAGE_WARNING, kurulu_degil_msg, kurulu_degil_detay);
        return;
    }

    int bit = exe_bit_sayisi(kurulu_yol);
    if (bit == 0) bit = st->son_bit;

    masaustu_kisayolu_olustur(st, kurulu_yol, bit, TRUE);
}

static void on_sil_tiklandi(GtkButton *button, gpointer user_data) {
    (void)button;
    AppState *st = (AppState *)user_data;

    GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(st->liste_view));
    GtkTreeModel *model;
    GtkTreeIter iter;
    if (!gtk_tree_selection_get_selected(sel, &model, &iter)) return;

    gchar *yol = NULL;
    gtk_tree_model_get(model, &iter, 1, &yol, -1);
    if (!yol) return;

    char kurulu_yol[2048];
    char kok_klasor[1200];
    gboolean klasor_silinecek = FALSE;
    if (kurulu_uygulama_bul(yol, kurulu_yol, sizeof(kurulu_yol)) &&
        uygulama_kok_klasoru_bul(kurulu_yol, kok_klasor, sizeof(kok_klasor))) {
        klasor_silinecek = TRUE;
    }

    const char *soru = st->dil == DIL_TR_TR
        ? "Secili oge listeden kaldirilsin mi?"
        : "Remove the selected item from the list?";

    char alt_metin[1600];
    if (st->dil == DIL_TR_TR) {
        if (klasor_silinecek) {
            snprintf(alt_metin, sizeof(alt_metin),
                     "Liste ogesi: %s\nKurulu klasor de silinecek:\n%s",
                     dosya_adi_al(yol), kok_klasor);
        } else {
            snprintf(alt_metin, sizeof(alt_metin),
                     "Liste ogesi: %s\nProgram Files icinde kurulu klasor bulunamadi.",
                     dosya_adi_al(yol));
        }
    } else {
        if (klasor_silinecek) {
            snprintf(alt_metin, sizeof(alt_metin),
                     "List item: %s\nInstalled folder will also be removed:\n%s",
                     dosya_adi_al(yol), kok_klasor);
        } else {
            snprintf(alt_metin, sizeof(alt_metin),
                     "List item: %s\nNo installed folder found under Program Files.",
                     dosya_adi_al(yol));
        }
    }

    GtkWidget *dialog = gtk_message_dialog_new(
        GTK_WINDOW(st->window),
        GTK_DIALOG_MODAL,
        GTK_MESSAGE_WARNING,
        GTK_BUTTONS_YES_NO,
        "%s",
        soru
    );
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s", alt_metin);
    gint yanit = gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);

    if (yanit == GTK_RESPONSE_YES) {
        if (klasor_silinecek) {
            gchar *quoted_dir = g_shell_quote(kok_klasor);
            char rm_cmd[2800];
            snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf %s", quoted_dir);
            int ret = system(rm_cmd);
            (void)ret;
            g_free(quoted_dir);
        }

        int bulunan_idx = -1;
        for (int i = 0; i < st->liste_sayisi; i++) {
            if (strcmp(st->exe_listesi[i], yol) == 0) {
                bulunan_idx = i;
                break;
            }
        }
        if (bulunan_idx >= 0) {
            for (int i = bulunan_idx; i < st->liste_sayisi - 1; i++) {
                snprintf(st->exe_listesi[i], sizeof(st->exe_listesi[0]), "%s", st->exe_listesi[i + 1]);
            }
            st->liste_sayisi--;
        }

        gtk_list_store_remove(st->liste_store, &iter);
        listeyi_kaydet(st);

        GtkTreeIter ilk_iter;
        if (gtk_tree_model_get_iter_first(model, &ilk_iter)) {
            gtk_tree_selection_select_iter(sel, &ilk_iter);
            gchar *yeni_yol = NULL;
            gtk_tree_model_get(model, &ilk_iter, 1, &yeni_yol, -1);
            if (yeni_yol) {
                listeden_sec(st, yeni_yol);
                g_free(yeni_yol);
            }
        } else {
            st->secili_yol[0] = '\0';
            st->dosya_gecerli = FALSE;
            gtk_widget_set_sensitive(st->btn_calistir, FALSE);
            gtk_widget_set_sensitive(st->btn_kisayol, FALSE);
            gtk_widget_set_sensitive(st->btn_sil, FALSE);
            arayuz_metinlerini_uygula(st);
        }
    }

    g_free(yol);
}

static void dosya_birakildi(GtkWidget *widget,
                            GdkDragContext *context,
                            gint x,
                            gint y,
                            GtkSelectionData *data,
                            guint info,
                            guint time,
                            gpointer user_data) {
    (void)widget;
    (void)x;
    (void)y;
    (void)info;

    AppState *st = (AppState *)user_data;
    gchar **uris = gtk_selection_data_get_uris(data);
    gboolean basarili = FALSE;

    if (uris && uris[0]) {
        gchar *dosya_yolu = g_filename_from_uri(uris[0], NULL, NULL);
        if (dosya_yolu) {
            if (!uzanti_exe_mi(dosya_yolu)) {
                st->dosya_gecerli = FALSE;
                st->secili_yol[0] = '!';
                gtk_widget_set_sensitive(st->btn_calistir, FALSE);
                gtk_widget_set_sensitive(st->btn_kisayol, FALSE);
                arayuz_metinlerini_uygula(st);
            } else {
                listeye_ekle_ve_sec(st, dosya_yolu, TRUE);
            }
            g_free(dosya_yolu);
            basarili = TRUE;
        }
        g_strfreev(uris);
    }

    gtk_drag_finish(context, basarili, FALSE, time);
}

static void secili_exe_calistir(GtkButton *button, gpointer user_data) {
    (void)button;
    AppState *st = (AppState *)user_data;
    if (!st->dosya_gecerli || st->secili_yol[0] == '\0') return;

    char kurulu_yol[2048];
    const char *calistirilacak = st->secili_yol;
    gboolean kurulu_bulundu = kurulu_uygulama_bul(st->secili_yol, kurulu_yol, sizeof(kurulu_yol));
    if (kurulu_bulundu) {
        calistirilacak = kurulu_yol;
    }

    int bit = exe_bit_sayisi(calistirilacak);
    if (bit == 0) bit = st->son_bit;

    if (kurulu_bulundu) {
        masaustu_kisayolu_olustur(st, calistirilacak, bit, FALSE);
    }

    gchar *quoted_exe = g_shell_quote(calistirilacak);
    char komut[4500];

    if (st->arm_mi) {
        if (bit == 64) {
            snprintf(komut, sizeof(komut), "box64 wine64 %s &", quoted_exe);
        } else {
            snprintf(komut, sizeof(komut), "box86 wine %s &", quoted_exe);
        }
    } else {
        snprintf(komut, sizeof(komut), "wine %s &", quoted_exe);
    }

    int ret = system(komut);
    (void)ret;
    g_free(quoted_exe);
    arayuz_metinlerini_uygula(st);
}

static void on_kurulum_tiklandi(GtkButton *button, gpointer user_data) {
    (void)button;
    eksik_araclari_yukle((AppState *)user_data);
}

static void on_yenile_tiklandi(GtkButton *button, gpointer user_data) {
    (void)button;
    arayuz_metinlerini_uygula((AppState *)user_data);
}

static void pencere_olustur(GtkApplication *app, gpointer user_data) {
    (void)user_data;

    AppState *st = g_new0(AppState, 1);
    st->dil = dili_yukle();
    st->dosya_gecerli = FALSE;
    st->secili_yol[0] = '\0';

    struct utsname sysinfo_data;
    if (uname(&sysinfo_data) == 0) {
        snprintf(st->mimari, sizeof(st->mimari), "%s", sysinfo_data.machine);
    } else {
        snprintf(st->mimari, sizeof(st->mimari), "unknown");
    }

    st->arm_mi = (strstr(st->mimari, "arm") != NULL || strstr(st->mimari, "aarch64") != NULL);

    st->window = gtk_application_window_new(app);
    gtk_window_set_title(GTK_WINDOW(st->window), "Roset7");
    gtk_window_set_default_size(GTK_WINDOW(st->window), 860, 480);

    GtkWidget *dis_kutu = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_container_set_border_width(GTK_CONTAINER(dis_kutu), 12);
    gtk_container_add(GTK_CONTAINER(st->window), dis_kutu);

    GtkWidget *ust_bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_size_request(ust_bar, -1, 28);
    gtk_box_pack_start(GTK_BOX(dis_kutu), ust_bar, FALSE, FALSE, 0);

    GtkWidget *lbl_marka = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(lbl_marka), "<b>Roset7</b>");
    gtk_box_pack_start(GTK_BOX(ust_bar), lbl_marka, FALSE, FALSE, 4);

    GtkWidget *btn_ayar = gtk_button_new_with_label("⚙");
    gtk_widget_set_tooltip_text(btn_ayar, "Settings / Ayarlar");
    g_signal_connect(btn_ayar, "clicked", G_CALLBACK(on_ayarlar_tiklandi), st);
    gtk_box_pack_end(GTK_BOX(ust_bar), btn_ayar, FALSE, FALSE, 0);

    GtkWidget *ayirici = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_box_pack_start(GTK_BOX(dis_kutu), ayirici, FALSE, FALSE, 0);

    GtkWidget *ana_kutu = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
    gtk_widget_set_vexpand(ana_kutu, TRUE);
    gtk_box_pack_start(GTK_BOX(dis_kutu), ana_kutu, TRUE, TRUE, 0);

    st->sol_cerceve = gtk_frame_new(".exe Listesi (Surukle - Birak)");
    gtk_widget_set_hexpand(st->sol_cerceve, TRUE);
    gtk_widget_set_vexpand(st->sol_cerceve, TRUE);
    gtk_box_pack_start(GTK_BOX(ana_kutu), st->sol_cerceve, TRUE, TRUE, 0);

    GtkWidget *sol_kutu = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_container_set_border_width(GTK_CONTAINER(sol_kutu), 12);
    gtk_container_add(GTK_CONTAINER(st->sol_cerceve), sol_kutu);

    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_AUTOMATIC,
                                   GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_box_pack_start(GTK_BOX(sol_kutu), scroll, TRUE, TRUE, 0);

    st->liste_store = gtk_list_store_new(2, G_TYPE_STRING, G_TYPE_STRING);
    st->liste_view = gtk_tree_view_new_with_model(GTK_TREE_MODEL(st->liste_store));
    gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(st->liste_view), FALSE);

    GtkCellRenderer *renderer = gtk_cell_renderer_text_new();
    GtkTreeViewColumn *col = gtk_tree_view_column_new_with_attributes(".exe", renderer, "text", 0, NULL);
    gtk_tree_view_append_column(GTK_TREE_VIEW(st->liste_view), col);

    GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(st->liste_view));
    g_signal_connect(sel, "changed", G_CALLBACK(on_liste_secim_degisti), st);
    gtk_container_add(GTK_CONTAINER(scroll), st->liste_view);

    st->lbl_secili = gtk_label_new("");
    gtk_label_set_line_wrap(GTK_LABEL(st->lbl_secili), TRUE);
    gtk_label_set_xalign(GTK_LABEL(st->lbl_secili), 0.0f);
    gtk_box_pack_start(GTK_BOX(sol_kutu), st->lbl_secili, FALSE, FALSE, 0);

    GtkWidget *alt_buton_kutu = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(sol_kutu), alt_buton_kutu, FALSE, FALSE, 0);

    st->btn_calistir = gtk_button_new_with_label("Secili .exe Dosyasini Calistir");
    gtk_widget_set_hexpand(st->btn_calistir, TRUE);
    gtk_widget_set_sensitive(st->btn_calistir, FALSE);
    g_signal_connect(st->btn_calistir, "clicked", G_CALLBACK(secili_exe_calistir), st);
    gtk_box_pack_start(GTK_BOX(alt_buton_kutu), st->btn_calistir, TRUE, TRUE, 0);

    st->btn_kisayol = gtk_button_new_with_label("Masaustu Kisayolu Olustur");
    gtk_widget_set_sensitive(st->btn_kisayol, FALSE);
    g_signal_connect(st->btn_kisayol, "clicked", G_CALLBACK(on_kisayol_tiklandi), st);
    gtk_box_pack_start(GTK_BOX(alt_buton_kutu), st->btn_kisayol, FALSE, FALSE, 0);

    st->btn_sil = gtk_button_new_with_label("Listeden Sil ve Kaldir");
    gtk_widget_set_sensitive(st->btn_sil, FALSE);
    g_signal_connect(st->btn_sil, "clicked", G_CALLBACK(on_sil_tiklandi), st);
    gtk_box_pack_start(GTK_BOX(alt_buton_kutu), st->btn_sil, FALSE, FALSE, 0);

    GtkTargetEntry targets[] = {
        { "text/uri-list", 0, 0 }
    };
    gtk_drag_dest_set(st->sol_cerceve,
                      GTK_DEST_DEFAULT_ALL,
                      targets,
                      1,
                      GDK_ACTION_COPY);
    g_signal_connect(st->sol_cerceve, "drag-data-received", G_CALLBACK(dosya_birakildi), st);

    st->sag_cerceve = gtk_frame_new("Sistem ve Arac Durumu");
    gtk_widget_set_size_request(st->sag_cerceve, 270, -1);
    gtk_box_pack_start(GTK_BOX(ana_kutu), st->sag_cerceve, FALSE, FALSE, 0);

    GtkWidget *sag_kutu = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_container_set_border_width(GTK_CONTAINER(sag_kutu), 14);
    gtk_container_add(GTK_CONTAINER(st->sag_cerceve), sag_kutu);

    st->lbl_baslik = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(st->lbl_baslik), 0.0f);
    gtk_box_pack_start(GTK_BOX(sag_kutu), st->lbl_baslik, FALSE, FALSE, 0);

    st->lbl_durum = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(st->lbl_durum), 0.0f);
    gtk_box_pack_start(GTK_BOX(sag_kutu), st->lbl_durum, FALSE, FALSE, 4);

    st->btn_yenile = gtk_button_new_with_label("Durumu Yenile");
    g_signal_connect(st->btn_yenile, "clicked", G_CALLBACK(on_yenile_tiklandi), st);
    gtk_box_pack_start(GTK_BOX(sag_kutu), st->btn_yenile, FALSE, FALSE, 0);

    st->btn_kur = gtk_button_new_with_label("Eksik Araclari Yukle");
    g_signal_connect(st->btn_kur, "clicked", G_CALLBACK(on_kurulum_tiklandi), st);
    gtk_box_pack_end(GTK_BOX(sag_kutu), st->btn_kur, FALSE, FALSE, 0);

    listeyi_yukle(st);
    arayuz_metinlerini_uygula(st);
    gtk_widget_show_all(st->window);

    if (!st->wine_var || (st->arm_mi && (!st->box86_var || !st->box64_var))) {
        eksik_araclari_yukle(st);
    }
}

int main(int argc, char **argv) {
    GtkApplication *app = gtk_application_new("org.roset7.app", G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(pencere_olustur), NULL);
    int status = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return status;
}