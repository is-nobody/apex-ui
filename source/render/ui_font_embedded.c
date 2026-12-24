// source/render/ui_font_embedded.c
// Self-extraction of the builtin Sinter font for the Sinter UI library
// https://github.com/is-nobody/sinter-ui
// MIT license

#include "ui_text.h"
#include "ui_font_embedded.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdbool.h>

#ifdef _WIN32
#  include <windows.h>
#else
#  include <sys/stat.h>
#  include <sys/types.h>
#  include <unistd.h>
#  include <errno.h>
#endif

// concatenates dir, a separator and name into a freshly allocated string
static char* join_path(const char* dir, const char* name) {
    size_t n = strlen(dir) + strlen(name) + 2;         // separator plus terminator
    char* out = (char*)malloc(n);
    if (!out) return NULL;                             // allocation failed
#ifdef _WIN32
    snprintf(out, n, "%s\\%s", dir, name);             // windows separators
#else
    snprintf(out, n, "%s/%s", dir, name);
#endif
    return out;
}

// true when the path exists and is a directory
static bool dir_exists(const char* path) {
#ifdef _WIN32
    DWORD attrs = GetFileAttributesA(path);            // one attributes query
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY);
#else
    struct stat st;                                    // one stat call
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

// creates a single directory; true when it exists afterwards
static bool make_dir(const char* path) {
#ifdef _WIN32
    if (CreateDirectoryA(path, NULL)) return true;      // created by this call
    return GetLastError() == ERROR_ALREADY_EXISTS && dir_exists(path);
#else
    if (mkdir(path, 0777) == 0) return true;           // created by this call
    return errno == EEXIST && dir_exists(path);        // someone else made it first
#endif
}

// creates every missing component of dir (mkdir -p for the cache path)
static bool ensure_dir(const char* dir) {
    char* buf = (char*)malloc(strlen(dir) + 1);        // writable copy of the path
    if (!buf) return false;
    strcpy(buf, dir);
    bool ok = true;                                    // every prefix created so far
    for (char* p = buf + 1; *p && ok; p++) {           // start past the root/drive
        if (*p == '/' || *p == '\\') {                 // component boundary
            char sep = *p;
            *p = '\0';                                 // terminate the prefix
            ok = make_dir(buf);
            *p = sep;                                  // restore the separator
        }
    }
    ok = ok && make_dir(buf);                          // the final component
    free(buf);
    return ok && dir_exists(dir);
}

// builds base/sub, creates it, and returns it (allocated) when usable
static char* try_dir(const char* base, const char* sub) {
    if (!base || !*base) return NULL;                  // unset env var: skip
    char* dir = join_path(base, sub);
    if (!dir) return NULL;                             // allocation failed
    if (!ensure_dir(dir)) { free(dir); return NULL; }  // not writable: skip
    return dir;
}

#ifdef _WIN32

// windows: %LOCALAPPDATA%\sinter-ui\cache, then the temp directory
static char* font_cache_dir(void) {
    char* dir = try_dir(getenv("LOCALAPPDATA"), "sinter-ui\\cache");  // per-user, persistent
    if (dir) return dir;
    dir = try_dir(getenv("TEMP"), "sinter-ui");           // roaming profiles
    if (dir) return dir;
    return try_dir(getenv("TMP"), "sinter-ui");           // last resort
}

#else

// posix: xdg cache, then a home cache, then the temp directory
static char* font_cache_dir(void) {
    char* dir = try_dir(getenv("XDG_CACHE_HOME"), "sinter-ui");      // explicit xdg cache
    if (dir) return dir;

    const char* home = getenv("HOME");
    if (home && *home) {
#ifdef __APPLE__
        dir = try_dir(home, "Library/Caches/sinter-ui");             // macos convention
#else
        dir = try_dir(home, ".cache/sinter-ui");                      // xdg default cache
#endif
        if (dir) return dir;
    }

    dir = try_dir(getenv("TMPDIR"), "sinter-ui");                    // os-provided temp
    if (dir) return dir;
    return try_dir("/tmp", "sinter-ui");                             // posix baseline
}

#endif

// reads an entire file into a freshly allocated buffer, null on any failure
static uint8_t* read_file(const char* path, size_t* out_len) {
    FILE* f = fopen(path, "rb");                       // binary mode: no translation
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);                             // measure the size
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);                             // rewind to the start
    if (sz <= 0) { fclose(f); return NULL; }            // empty or unseekable
    uint8_t* buf = (uint8_t*)malloc((size_t)sz);
    if (!buf) { fclose(f); return NULL; }              // allocation failed
    size_t got = fread(buf, 1, (size_t)sz, f);          // slurp the whole file
    fclose(f);
    if (got != (size_t)sz) { free(buf); return NULL; } // short read: discard
    *out_len = (size_t)sz;
    return buf;                                        // caller owns the buffer
}

// writes data to a staging file, then atomically replaces path with it
static bool write_file_atomic(const char* path, const uint8_t* data, size_t len) {
    size_t n = strlen(path) + 8;                       // room for the ".tmp" suffix
    char* tmp = (char*)malloc(n);
    if (!tmp) return false;                            // allocation failed
    snprintf(tmp, n, "%s.tmp", path);                  // staging name next to it

    bool ok = false;                                   // outcome of the write
    FILE* f = fopen(tmp, "wb");
    if (f) {
        ok = fwrite(data, 1, len, f) == len;           // full write required
        fclose(f);
    }
    if (ok) {
#ifdef _WIN32
        ok = MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING) != 0;
#else
        ok = rename(tmp, path) == 0;                   // atomic swap on posix
#endif
    }
    if (!ok) remove(tmp);                              // drop the staging file
    free(tmp);
    return ok;
}

// reads the extracted font and reports whether it matches the builtin bytes
static bool cache_matches(const char* path, uint8_t** out_data, size_t* out_len) {
    size_t len = 0;
    uint8_t* data = read_file(path, &len);             // the previous extraction
    if (!data) return false;                           // not extracted yet
    if (len != ui_font_embedded_size ||
        memcmp(data, ui_font_embedded_bytes, len) != 0) {
        free(data);                                    // stale or foreign bytes
        return false;
    }
    *out_data = data;                                  // verified copy of the font
    *out_len = len;
    return true;
}

// prints the in-memory notice once per process; extraction is best-effort
static void report_in_memory(const char* where) {
    static bool reported = false;                     // keep the log line unique
    if (reported) return;
    reported = true;
    fprintf(stderr, "[ui] builtin font not extractable (%s); using the in-memory copy\n",
            where);
}

// self-extracts the builtin font and decodes it; see ui_text.h
UiFont* ui_font_load_embedded(void) {
    if (ui_font_embedded_size == 0)
        return NULL;                                   // built without the font

    char* dir = font_cache_dir();                      // first writable cache location
    if (dir) {
        char* path = join_path(dir, "sinter-font.ttf");  // where the ttf is extracted to
        free(dir);
        if (!path)                                     // allocation failed: skip the cache
            return ui_font_load_memory(ui_font_embedded_bytes, ui_font_embedded_size);

        uint8_t* data = NULL;                          // bytes read from the cache
        size_t len = 0;
        if (cache_matches(path, &data, &len)) {        // verified copy already there
            UiFont* f = ui_font_load_memory(data, len);  // decode the extracted file
            free(data);
            if (f) { free(path); return f; }           // running off the extraction
        } else if (write_file_atomic(path, ui_font_embedded_bytes,
                                     ui_font_embedded_size)) {
            // extracted for future runs; decoded below from the same bytes
        } else {
            report_in_memory(path);                    // cache exists but is unwritable
        }
        free(path);
    } else {
        report_in_memory("no writable cache directory"); // nothing to extract into
    }

    // no cache possible (read-only fs, sandbox, no home) or decode of the
    // extracted copy failed: decode straight from the binary
    return ui_font_load_memory(ui_font_embedded_bytes, ui_font_embedded_size);
}