// The home-screen app. The payload installs it itself: a "web app" title that is just a name, an icon and a
// deeplink to this server's page, so opening it on the TV shows the interface. No app binary and no file
// copying: sending the .elf is the whole installation (the same way Payload Manager and ftpsrv do it).
#include "app.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define TILE_ID "DBMG00001"

#ifdef __PROSPERO__
#include <ps5/kernel.h>

// The installer library is linked, AFTER the user and system service libraries (see build.sh): loaded before
// them, the console stops the whole process.
int sceUserServiceInitialize(void *);
int sceAppInstUtilInitialize(void);
int sceAppInstUtilTerminate(void);
int sceAppInstUtilAppInstallAll(void *);

// Registers <root>/<TILE_ID> with the console. 0 = done.
static int register_title(const char *root) {
    int prio = 256;
    plat_log("installer: user service 0x%08x", (unsigned)sceUserServiceInitialize(&prio));
    int rc = sceAppInstUtilInitialize();
    plat_log("installer: initialize 0x%08x", (unsigned)rc);
    if (rc) return rc;
    int (*title_dir)(const char *, const char *, void *) = NULL;
    uint32_t handle;
    if (!kernel_dynlib_handle(-1, "libSceAppInstUtil.sprx", &handle)) // sceAppInstUtilAppInstallTitleDir
        title_dir = (void *)kernel_dynlib_resolve(-1, handle, "Wudg3Xe3heE");
    char dir[300];
    snprintf(dir, sizeof dir, "%s/", root);
    plat_log("installer: calling %s", title_dir ? "install-title" : "install-all");
    rc = title_dir ? title_dir(TILE_ID, dir, 0) : sceAppInstUtilAppInstallAll(0);
    plat_log("installer: %s 0x%08x", title_dir ? "install-title" : "install-all", (unsigned)rc);
    sceAppInstUtilTerminate();
    return rc;
}
#else
static int register_title(const char *root) {
    (void)root; // the PC build only writes the files (for the tests)
    return 0;
}
#endif

static int same_file(const char *path, const void *data, size_t len) {
    struct stat st;
    if (stat(path, &st) != 0 || (size_t)st.st_size != len) return 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    char *buf = malloc(len);
    int same = buf && fread(buf, 1, len, f) == len && !memcmp(buf, data, len);
    free(buf);
    fclose(f);
    return same;
}

static int put_file(const char *path, const void *data, size_t len) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    int ok = fwrite(data, 1, len, f) == len;
    return fclose(f) == 0 && ok ? 0 : -1;
}

static void install(int port) {
#ifdef __PROSPERO__
    const char *root = "/user/app";
#else
    const char *root = getenv("DEBRID_TILE_ROOT"); // tests; unset = no app
    if (!root) return;
#endif
    const asset *icon = asset_find("icon0.png");
    if (!icon) return;
    char param[600];
    int n = snprintf(param, sizeof param,
                     "{\n"
                     "  \"titleId\": \"" TILE_ID "\",\n"
                     "  \"applicationCategoryType\": 65536,\n"
                     "  \"deeplinkUri\": \"http://127.0.0.1:%d/\",\n"
                     "  \"localizedParameters\": {\n"
                     "    \"defaultLanguage\": \"en-US\",\n"
                     "    \"en-US\": {\"titleName\": \"" APP_NAME "\"}\n"
                     "  }\n"
                     "}\n",
                     port);

    char dir[400], param_path[460], icon_path[460], done_path[600];
    snprintf(dir, sizeof dir, "%s/" TILE_ID "/sce_sys", root);
    snprintf(param_path, sizeof param_path, "%s/param.json", dir);
    snprintf(icon_path, sizeof icon_path, "%s/icon0.png", dir);
    // Written once the console has accepted the app, so a failed registration is tried again next start.
    snprintf(done_path, sizeof done_path, "%s/tile.json", plat_app_dir());
    if (same_file(param_path, param, (size_t)n) && same_file(icon_path, icon->data, icon->len) &&
        same_file(done_path, param, (size_t)n))
        return; // installed and up to date (deleting the app from the home screen removes these files)

    if (mkdir_p(dir) != 0 || put_file(param_path, param, (size_t)n) || put_file(icon_path, icon->data, icon->len)) {
        plat_log("home screen app: cannot write %s", dir);
        return;
    }
    int rc = register_title(root);
    if (rc) {
        plat_log("home screen app: the console refused it (0x%08x); the page still works", (unsigned)rc);
        plat_notify(APP_NAME ": could not add the home screen app (0x%08x)", (unsigned)rc);
        return;
    }
    put_file(done_path, param, (size_t)n);
    plat_notify(APP_NAME " is on your home screen");
}

static void *install_thread(void *arg) {
    install((int)(intptr_t)arg);
    return NULL;
}

void tile_install(int port) {
    if (plat_start_thread(install_thread, (void *)(intptr_t)port)) plat_log("home screen app: no thread for it");
}
