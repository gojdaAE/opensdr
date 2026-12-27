/*
--------------------------------------------------------------------------------
This library is free software; you can redistribute it and/or
modify it under the terms of the GNU Library General Public
License as published by the Free Software Foundation; either
version 2 of the License, or (at your option) any later version.
This library is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
Library General Public License for more details.
You should have received a copy of the GNU Library General Public
License along with this library; if not, write to the
Free Software Foundation, Inc., 51 Franklin St, Fifth Floor,
Boston, MA  02110-1301, USA.
--------------------------------------------------------------------------------
*/

// Copyright (c) 2016 John Seamons, ZL4VO/KF6VO
// OpenSDR GitHub Releases Auto-Updater (Windows & Linux native builds)

#include "types.h"
#include "config.h"
#include "kiwi.h"
#include "mem.h"
#include "misc.h"
#include "str.h"
#include "timer.h"
#include "web.h"
#include "cfg.h"
#include "coroutines.h"
#include "net.h"
#include "rx.h"
#include "rx_util.h"
#include "services.h"
#include "peri.h"
#include "sha256.h"
#include "jsmn.h"
#ifdef NATIVE_HARNESS
#include "system.h"
#endif

#include <types.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

static bool update_pending = false, update_task_running = false, update_in_progress = false;
static bool update_restart_required = false;
static time_t last_update_check;
static u4_t next_update_check;
static int pending_maj = -1, pending_min = -1;
static std::string pending_date, pending_filename, pending_changes;
static std::string requested_release_tag;

static bool file_auto_download_check = false;
static bool file_auto_download_oneshot = false;

static const long update_download_timeout_s = 180;
static const u4_t update_check_interval_s = 24 * 60 * 60;

static const char* kDefaultGitHubRepo = "gojdaAE/opensdr";

static std::string update_root_str()
{
#ifdef NATIVE_HARNESS
    const char* root = getenv("WEBSDR_UPDATE_ROOT");
    if (root != NULL && root[0] != '\0')
        return std::string(root);
#ifdef _WIN32
    char exe_path[MAX_PATH] = {};
    DWORD len = GetModuleFileNameA(NULL, exe_path, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        std::string dir(exe_path, len);
        size_t slash = dir.find_last_of("\\/");
        if (slash != std::string::npos)
            return dir.substr(0, slash);
    }
    return ".";
#else
    char exe_path[4096] = {};
    ssize_t len = readlink("/proc/self/exe", exe_path, sizeof(exe_path) - 1);
    if (len > 0) {
        exe_path[len] = '\0';
        std::string dir(exe_path);
        size_t slash = dir.find_last_of('/');
        if (slash != std::string::npos)
            return dir.substr(0, slash);
    }
    return ".";
#endif
#else
    return "/media/mmcblk0p1";
#endif
}

static std::string update_dir()
{
    return update_root_str() + "/update";
}

static std::string update_github_repo()
{
    const char* repo = getenv("OPENSDR_UPDATE_REPO");
    if (repo != NULL && repo[0] != '\0' && strchr(repo, '/') != NULL)
        return std::string(repo);
    return std::string(kDefaultGitHubRepo);
}

static std::string update_api_base()
{
#ifdef NATIVE_HARNESS
    const char* base = getenv("WEBSDR_UPDATE_API_BASE");
    if (base != NULL && strncmp(base, "http://127.0.0.1:", 17) == 0)
        return std::string(base);
    return std::string("https://api.github.com/repos/") + update_github_repo();
#else
    return "https://www.rx-888.com/api";
#endif
}

static bool is_valid_release_url(const std::string& url)
{
#ifdef NATIVE_HARNESS
    std::string base = update_api_base();
    if (base.compare(0, 17, "http://127.0.0.1:") == 0)
        return url.compare(0, 17, "http://127.0.0.1:") == 0;
#endif
    return url.compare(0, 8, "https://") == 0;
}

enum fail_reason_e {
    FAIL_NONE = 0,
    FAIL_FS_FULL = 1,
    FAIL_NO_INET = 2,
    FAIL_NO_GITHUB = 3,
    FAIL_GIT = 4,
    FAIL_VERSION = 5,
    FAIL_DOWNLOAD = 6,
    FAIL_CHECKSUM = 7,
    FAIL_INSTALL = 8
};
fail_reason_e fail_reason;

static bool sha256_file(const char* filename, char actual[65]);

static bool regular_file_exists(const std::string& path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

static std::string staged_binary_path()
{
#ifdef _WIN32
    return update_root_str() + "/websdr_new.exe";
#else
    return update_root_str() + "/websdr_new.bin";
#endif
}

static void update_restart_required_refresh()
{
#ifdef NATIVE_HARNESS
    update_restart_required = regular_file_exists(staged_binary_path());
#else
    char running_digest[65], installed_digest[65];
    update_restart_required = sha256_file("/proc/self/exe", running_digest) &&
                              sha256_file((update_root_str() + "/websdr.bin").c_str(), installed_digest) &&
                              strcmp(running_digest, installed_digest) != 0;
#endif
}

static void report_result(conn_t* conn) {
    assert(conn != NULL);
    char* date_m = kiwi_str_encode((char*)__DATE__);
    char* time_m = kiwi_str_encode((char*)__TIME__);
    char* release_date_m = kiwi_str_encode((char*)pending_date.c_str());
    char* release_filename_m = kiwi_str_encode((char*)pending_filename.c_str());
    char* release_changes_m = kiwi_str_encode((char*)pending_changes.c_str());
    send_msg(conn, false, "MSG update_cb="
                          "{\"f\":%d,\"p\":%d,\"i\":%d,\"r\":%d,\"g\":%d,\"rr\":%d,"
                          "\"v1\":%d,\"v2\":%d,\"p1\":%d,\"p2\":%d,\"d\":\"%s\",\"t\":\"%s\","
                          "\"rd\":\"%s\",\"rf\":\"%s\",\"rc\":\"%s\",\"lc\":%lld}",
             fail_reason, update_pending, update_in_progress, rx_chans, gps_chans,
             update_restart_required, version_maj, version_min, pending_maj, pending_min, date_m, time_m,
             release_date_m, release_filename_m, release_changes_m, (long long) last_update_check);
    kiwi_ifree(date_m, "date_m");
    kiwi_ifree(time_m, "time_m");
    kiwi_ifree(release_date_m, "release_date_m");
    kiwi_ifree(release_filename_m, "release_filename_m");
    kiwi_ifree(release_changes_m, "release_changes_m");
}

static void report_progress(conn_t* conn, const char* msg) {
    assert(conn != NULL);
    char* msg_m = kiwi_str_encode((char*)msg);
    send_msg(conn, false, "MSG update_cb={\"msg\":\"%s\"}\n", msg_m);
    kiwi_ifree(msg_m, "msg_m");
}

typedef struct {
    std::string tag, date, filename, sha256, link, mirror, changes;
    int maj = -1, min = -1;
    bool prerelease = false;
    bool draft = false;
} release_t;

static int json_skip(const jsmntok_t* tok, int index)
{
    int next = index + 1;
    for (int i = 0; i < tok[index].size; i++)
        next = json_skip(tok, next);
    return next;
}

static bool json_token_eq(const char* json, const jsmntok_t* tok, const char* value)
{
    int len = tok->end - tok->start;
    return tok->type == JSMN_STRING && (int) strlen(value) == len &&
        strncmp(&json[tok->start], value, len) == 0;
}

static int json_object_value(const char* json, const jsmntok_t* tok, int object, const char* key)
{
    if (object < 0 || tok[object].type != JSMN_OBJECT)
        return -1;

    int pos = object + 1;
    for (int i = 0; i < tok[object].size; i++) {
        if (json_token_eq(json, &tok[pos], key))
            return pos + 1;
        pos = json_skip(tok, pos + 1);
    }
    return -1;
}

static std::string json_unescape(const char* s, int len)
{
    std::string out;
    out.reserve(len);
    for (int i = 0; i < len; i++) {
        if (s[i] == '\\' && i + 1 < len) {
            char c = s[++i];
            switch (c) {
                case 'n': out.push_back('\n'); break;
                case 'r': break;
                case 't': out.push_back(' '); break;
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                default: out.push_back(c); break;
            }
        } else if (s[i] != '\r') {
            out.push_back(s[i]);
        }
    }
    return out;
}

static bool json_string_value(const char* json, const jsmntok_t* tok, int index, std::string* value)
{
    if (index < 0 || tok[index].type != JSMN_STRING)
        return false;
    *value = json_unescape(&json[tok[index].start], tok[index].end - tok[index].start);
    return true;
}

static bool json_bool_value(const char* json, const jsmntok_t* tok, int index, bool def_val)
{
    if (index < 0 || tok[index].type != JSMN_PRIMITIVE)
        return def_val;
    int len = tok[index].end - tok[index].start;
    if (len == 4 && strncmp(&json[tok[index].start], "true", 4) == 0) return true;
    if (len == 5 && strncmp(&json[tok[index].start], "false", 5) == 0) return false;
    return def_val;
}

static std::string to_lower_ascii(const std::string& s)
{
    std::string out = s;
    for (size_t i = 0; i < out.size(); i++)
        out[i] = static_cast<char>(tolower(static_cast<unsigned char>(out[i])));
    return out;
}

// Parse SemVer ("v1.0.1", "1.2.3", "v1.2") or date ("2026-12-25", "20261225") into monotonic (maj, min)
static bool parse_version_tag(const std::string& tag, const std::string& published_date, int* maj, int* min)
{
    const char* s = tag.c_str();
    while (*s == 'v' || *s == 'V') s++;

    int a = 0, b = 0, c = 0;
    if (sscanf(s, "%d.%d.%d", &a, &b, &c) == 3 && a >= 0 && a < 100 && b >= 0 && b < 100 && c >= 0 && c < 100) {
        *maj = a;
        *min = b * 100 + c;
        return true;
    }
    if (sscanf(s, "%d.%d", &a, &b) == 2 && a >= 0 && a < 100 && b >= 0 && b < 100) {
        *maj = a;
        *min = b * 100;
        return true;
    }
    int year = 0, month = 0, day = 0;
    if (sscanf(s, "%4d-%2d-%2d", &year, &month, &day) == 3 && year >= 2020 && month >= 1 && month <= 12 && day >= 1 && day <= 31) {
        *maj = year;
        *min = month * 100 + day;
        return true;
    }
    if (published_date.size() >= 10 &&
        sscanf(published_date.c_str(), "%4d-%2d-%2d", &year, &month, &day) == 3 &&
        year >= 2020 && month >= 1 && month <= 12 && day >= 1 && day <= 31) {
        *maj = year;
        *min = month * 100 + day;
        return true;
    }
    return false;
}

static bool is_hex_sha256(const std::string& sha256)
{
    if (sha256.size() != 64)
        return false;
    for (size_t i = 0; i < sha256.size(); i++) {
        if (!isxdigit((unsigned char) sha256[i]))
            return false;
    }
    return true;
}

static bool is_safe_release_filename(const std::string& filename)
{
    if (filename.size() < 5)
        return false;
    bool ok_ext = (filename.size() >= 4 && filename.substr(filename.size() - 4) == ".zip") ||
                  (filename.size() >= 7 && filename.substr(filename.size() - 7) == ".tar.gz");
    if (!ok_ext)
        return false;
    for (size_t i = 0; i < filename.size(); i++) {
        unsigned char ch = filename[i];
        if (!isalnum(ch) && ch != '.' && ch != '_' && ch != '-')
            return false;
    }
    return true;
}

// Score GitHub release asset for current OS + architecture (0 = incompatible)
static int asset_platform_score(const std::string& filename)
{
    if (!is_safe_release_filename(filename)) return 0;
    std::string lo = to_lower_ascii(filename);
#ifdef _WIN32
    if (lo.find("win64") != std::string::npos && lo.size() >= 4 && lo.substr(lo.size() - 4) == ".zip") return 100;
    if (lo.find("win") != std::string::npos && lo.size() >= 4 && lo.substr(lo.size() - 4) == ".zip") return 50;
    return 0;
#elif defined(__aarch64__)
    if (lo.find("linux") != std::string::npos && (lo.find("aarch64") != std::string::npos || lo.find("arm64") != std::string::npos) &&
        lo.size() >= 7 && lo.substr(lo.size() - 7) == ".tar.gz") return 100;
    return 0;
#else
    if (lo.find("linux") != std::string::npos && (lo.find("x86_64") != std::string::npos || lo.find("amd64") != std::string::npos) &&
        lo.size() >= 7 && lo.substr(lo.size() - 7) == ".tar.gz") return 100;
    if (lo.find("linux") != std::string::npos && lo.find("arm") == std::string::npos && lo.find("aarch64") == std::string::npos &&
        lo.size() >= 7 && lo.substr(lo.size() - 7) == ".tar.gz") return 50;
    return 0;
#endif
}

static bool github_parse_release_obj(const char* json, const jsmntok_t* tok, int obj, release_t* out)
{
    if (obj < 0 || tok[obj].type != JSMN_OBJECT)
        return false;

    release_t r;
    if (!json_string_value(json, tok, json_object_value(json, tok, obj, "tag_name"), &r.tag) || r.tag.empty())
        return false;

    r.draft = json_bool_value(json, tok, json_object_value(json, tok, obj, "draft"), false);
    r.prerelease = json_bool_value(json, tok, json_object_value(json, tok, obj, "prerelease"), false);

    std::string pub;
    json_string_value(json, tok, json_object_value(json, tok, obj, "published_at"), &pub);
    if (pub.size() >= 10)
        r.date = r.tag + " (" + pub.substr(0, 10) + ")";
    else
        r.date = r.tag;

    if (!parse_version_tag(r.tag, pub, &r.maj, &r.min))
        return false;

    std::string body;
    if (json_string_value(json, tok, json_object_value(json, tok, obj, "body"), &body)) {
        if (body.size() > 4096) {
            size_t cut = body.rfind('\n', 4096);
            body.resize((cut != std::string::npos && cut > 512) ? cut : 4096);
        }
        r.changes = body;
    }

    int assets = json_object_value(json, tok, obj, "assets");
    if (assets < 0 || tok[assets].type != JSMN_ARRAY || tok[assets].size < 1)
        return false;

    int best_score = 0;
    int pos = assets + 1;
    for (int i = 0; i < tok[assets].size; i++) {
        if (tok[pos].type == JSMN_OBJECT) {
            std::string name, url, digest;
            if (json_string_value(json, tok, json_object_value(json, tok, pos, "name"), &name) &&
                json_string_value(json, tok, json_object_value(json, tok, pos, "browser_download_url"), &url) &&
                is_valid_release_url(url)) {
                int sc = asset_platform_score(name);
                if (sc > best_score) {
                    best_score = sc;
                    r.filename = name;
                    r.link = url;
                    r.sha256.clear();
                    if (json_string_value(json, tok, json_object_value(json, tok, pos, "digest"), &digest)) {
                        if (digest.compare(0, 7, "sha256:") == 0) digest.erase(0, 7);
                        if (is_hex_sha256(digest)) r.sha256 = digest;
                    }
                }
            }
        }
        pos = json_skip(tok, pos);
    }

    if (best_score <= 0 || r.filename.empty() || r.link.empty())
        return false;

    *out = r;
    return true;
}

static bool github_parse_releases_json(const char* json, bool include_prerelease, std::vector<release_t>* out_list)
{
    if (!json || !json[0]) return false;
    size_t len = strlen(json);
    jsmn_parser parser;
    jsmn_init(&parser);
    int ntok = jsmn_parse(&parser, json, len, NULL, 0);
    if (ntok < 1 || ntok > 32768)
        return false;

    std::vector<jsmntok_t> tok(static_cast<size_t>(ntok));
    jsmn_init(&parser);
    ntok = jsmn_parse(&parser, json, len, tok.data(), ntok);
    if (ntok < 1)
        return false;

    out_list->clear();
    if (tok[0].type == JSMN_OBJECT) {
        release_t r;
        if (github_parse_release_obj(json, tok.data(), 0, &r) && !r.draft && (include_prerelease || !r.prerelease)) {
            out_list->push_back(r);
        }
        return !out_list->empty();
    }
    if (tok[0].type == JSMN_ARRAY) {
        int pos = 1;
        for (int i = 0; i < tok[0].size; i++) {
            release_t r;
            if (github_parse_release_obj(json, tok.data(), pos, &r) && !r.draft && (include_prerelease || !r.prerelease)) {
                out_list->push_back(r);
            }
            pos = json_skip(tok.data(), pos);
        }
        return !out_list->empty();
    }
    return false;
}

static bool sha256_file(const char* filename, char actual[65])
{
    FILE* fp = fopen(filename, "rb");
    if (fp == NULL)
        return false;

    SHA256_CTX ctx;
    sha256_init(&ctx);
    u1_t buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), fp)) != 0)
        sha256_update(&ctx, buf, n);
    bool ok = !ferror(fp);
    fclose(fp);
    if (!ok)
        return false;

    u1_t digest[32];
    sha256_final(&ctx, digest);
    for (int i = 0; i < 32; i++)
        snprintf(&actual[i * 2], 3, "%02x", digest[i]);
    actual[64] = '\0';
    return true;
}

static bool sha256_file_matches(const char* filename, const std::string& expected)
{
    if (expected.empty()) return true; // digest optional on GitHub releases without sha256 field
    char actual[65];
    if (!sha256_file(filename, actual))
        return false;
    return strcasecmp(actual, expected.c_str()) == 0;
}

static bool copy_binary_file(const std::string& src, const std::string& dst)
{
    FILE* in = fopen(src.c_str(), "rb");
    if (!in) return false;
    std::string tmp = dst + ".tmp";
    FILE* out = fopen(tmp.c_str(), "wb");
    if (!out) { fclose(in); return false; }

    u1_t buf[32768];
    size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) { ok = false; break; }
    }
    if (ferror(in)) ok = false;
    fclose(in);
    if (fclose(out) != 0) ok = false;
    if (!ok) {
        unlink(tmp.c_str());
        return false;
    }

#ifdef _WIN32
    if (!MoveFileExA(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        unlink(dst.c_str());
        if (rename(tmp.c_str(), dst.c_str()) != 0) {
            unlink(tmp.c_str());
            return false;
        }
    }
#else
    chmod(tmp.c_str(), 0755);
    if (rename(tmp.c_str(), dst.c_str()) != 0) {
        unlink(tmp.c_str());
        return false;
    }
#endif
    return true;
}

static bool download_release(conn_t* conn, bool report, const release_t& release)
{
    std::string archive = update_dir() + "/" + release.filename;
    struct stat st;
    if (stat(archive.c_str(), &st) == 0 && st.st_size > 100000 && !release.sha256.empty() &&
        sha256_file_matches(archive.c_str(), release.sha256)) {
        if (report) report_progress(conn, "Using previously downloaded verified release package");
        return true;
    }
    if (stat(archive.c_str(), &st) == 0 || errno != ENOENT)
        unlink(archive.c_str());

    for (int attempt = 1; attempt <= 3; attempt++) {
        if (report) {
            char* msg;
            asprintf(&msg, "Downloading %s from GitHub (attempt %d of 3)", release.filename.c_str(), attempt);
            report_progress(conn, msg);
            kiwi_asfree(msg);
        }

        int status = curl_get_file_resume(release.link.c_str(), archive.c_str(), update_download_timeout_s);
        if (status == 0) {
            if (sha256_file_matches(archive.c_str(), release.sha256))
                return true;
            lprintf("UPDATE: downloaded package checksum did not match on attempt %d\n", attempt);
            unlink(archive.c_str());
        } else if (status == -2) {
            lprintf("UPDATE: stored partial download cannot be resumed; restarting\n");
            unlink(archive.c_str());
        }
    }
    return false;
}

static bool mkdir_if_needed(const std::string& dir)
{
#ifdef _WIN32
    if (win32_mkdir_compat(dir.c_str(), 0755) == 0 || errno == EEXIST)
        return true;
#else
    if (mkdir(dir.c_str(), 0755) == 0 || errno == EEXIST)
        return true;
#endif
    return false;
}

static bool update_dir_create()
{
    std::string dir = update_dir();
    if (mkdir_if_needed(dir))
        return true;

    lprintf("UPDATE: unable to create %s: %s\n", dir.c_str(), strerror(errno));
    fail_reason = FAIL_INSTALL;
    return false;
}

static int update_build(conn_t* conn, bool report, const release_t& release)
{
    int status = EXIT_FAILURE;
    std::string root = update_root_str();
    std::string archive = update_dir() + "/" + release.filename;
    std::string stage = update_dir() + "/stage";

    if (!update_dir_create())
        return EXIT_FAILURE;

    if (!download_release(conn, report, release)) {
        fail_reason = FAIL_DOWNLOAD;
        return EXIT_FAILURE;
    }

    if (report) report_progress(conn, "Extracting release archive");

#ifdef _WIN32
    // Clean stage directory and extract ZIP via built-in PowerShell Expand-Archive
    std::string cmd = "powershell -NoProfile -NonInteractive -Command \""
                      "if (Test-Path -LiteralPath '" + stage + "') { Remove-Item -Recurse -Force -LiteralPath '" + stage + "' }; "
                      "Expand-Archive -LiteralPath '" + archive + "' -DestinationPath '" + stage + "' -Force\"";
    if (system(cmd.c_str()) != 0) {
        lprintf("UPDATE: failed to extract ZIP archive %s\n", archive.c_str());
        fail_reason = FAIL_INSTALL;
        return EXIT_FAILURE;
    }

    std::string new_exe = stage + "/websdr.exe";
    if (!regular_file_exists(new_exe)) {
        lprintf("UPDATE: extracted archive does not contain websdr.exe\n");
        fail_reason = FAIL_INSTALL;
        return EXIT_FAILURE;
    }

    if (report) report_progress(conn, "Staging websdr_new.exe (preserving config & opensdr.conf)");
    if (!copy_binary_file(new_exe, root + "/websdr_new.exe")) {
        lprintf("UPDATE: failed to stage websdr_new.exe\n");
        fail_reason = FAIL_INSTALL;
        return EXIT_FAILURE;
    }
    if (regular_file_exists(stage + "/SDDC_FX3.img")) {
        copy_binary_file(stage + "/SDDC_FX3.img", root + "/SDDC_FX3.img");
    }
#else
    std::string clean_cmd = "rm -rf '" + stage + "' && mkdir -p '" + stage + "' && tar -xzf '" + archive + "' -C '" + stage + "'";
    if (system(clean_cmd.c_str()) != 0) {
        lprintf("UPDATE: failed to extract tar.gz archive %s\n", archive.c_str());
        fail_reason = FAIL_INSTALL;
        return EXIT_FAILURE;
    }

    std::string new_bin = stage + "/websdr.bin";
    if (!regular_file_exists(new_bin)) {
        lprintf("UPDATE: extracted archive does not contain websdr.bin\n");
        fail_reason = FAIL_INSTALL;
        return EXIT_FAILURE;
    }

    if (report) report_progress(conn, "Staging websdr_new.bin (preserving config & opensdr.conf)");
    if (!copy_binary_file(new_bin, root + "/websdr_new.bin")) {
        lprintf("UPDATE: failed to stage websdr_new.bin\n");
        fail_reason = FAIL_INSTALL;
        return EXIT_FAILURE;
    }
    if (regular_file_exists(stage + "/acarsdec")) {
        copy_binary_file(stage + "/acarsdec", root + "/acarsdec");
    }
    if (regular_file_exists(stage + "/SDDC_FX3.img")) {
        copy_binary_file(stage + "/SDDC_FX3.img", root + "/SDDC_FX3.img");
    }
#endif

    update_restart_required_refresh();
    status = EXIT_SUCCESS;
    return status;
}

static bool fetch_github_release(bool alpha, const std::string& specific_tag, release_t* out_rel)
{
    int status = -1;
    std::vector<release_t> list;
    std::string base = update_api_base();

    if (!specific_tag.empty()) {
        std::string url = base + "/releases/tags/" + specific_tag;
        kstr_t* meta = curl_get(url.c_str(), 15, &status);
        if (meta && status == 0 && github_parse_releases_json(kstr_sp(meta), true, &list) && !list.empty()) {
            *out_rel = list[0];
            kstr_free(meta);
            return true;
        }
        if (meta) kstr_free(meta);
        return false;
    }

    if (!alpha) {
        std::string url = base + "/releases/latest";
        kstr_t* meta = curl_get(url.c_str(), 15, &status);
        if (meta && status == 0 && github_parse_releases_json(kstr_sp(meta), false, &list) && !list.empty()) {
            *out_rel = list[0];
            kstr_free(meta);
            return true;
        }
        if (meta) kstr_free(meta);
    }

    // Alpha channel or fallback when /releases/latest has no stable release yet
    std::string url = base + "/releases?per_page=10";
    kstr_t* meta = curl_get(url.c_str(), 15, &status);
    if (meta && status == 0 && github_parse_releases_json(kstr_sp(meta), alpha, &list) && !list.empty()) {
        *out_rel = list[0];
        kstr_free(meta);
        return true;
    }
    if (meta) kstr_free(meta);
    return false;
}

static void _update_task(void* param) {
    conn_t* conn = (conn_t*)FROM_VOID_PARAM(param);
    bool force_check = (conn && conn->update_check == FORCE_CHECK);
    bool force_release = (conn && (conn->update_check == FORCE_RELEASE_BUILD ||
                                   conn->update_check == FORCE_RELEASE_BUILD_REBOOT));
    bool force_build = (conn && (conn->update_check == FORCE_BUILD || conn->update_check == FORCE_BUILD_REBOOT ||
                                 force_release));
    bool force_build_reboot = (conn && (conn->update_check == FORCE_BUILD_REBOOT ||
                                        conn->update_check == FORCE_RELEASE_BUILD_REBOOT));
    bool report = (force_check || force_build);
    bool release_changed, update_download, update_install;
    release_t release;
    fail_reason = FAIL_NONE;

    update_in_progress = true;
    last_update_check = time(NULL);

    bool err;
    bool alpha = admcfg_bool("update_channel", &err, CFG_OPTIONAL);
    if (err) alpha = false;

    lprintf("UPDATE: checking GitHub (%s) for updates\n", update_github_repo().c_str());
    if (force_check) update_pending = false;

    if (report) report_progress(conn, "Checking GitHub Releases...");

    if (!fetch_github_release(alpha, force_release ? requested_release_tag : std::string(), &release)) {
        lprintf("UPDATE: failed to get latest release from GitHub (%s)\n", update_api_base().c_str());
        fail_reason = FAIL_VERSION;
        if (report) report_result(conn);
        goto common_return;
    }

    pending_maj = release.maj;
    pending_min = release.min;
    pending_date = release.date;
    pending_filename = release.filename;
    pending_changes = release.changes;
    release_changed = (pending_maj > version_maj || (pending_maj == version_maj && pending_min > version_min));
    update_download = (admcfg_bool("update_check", &err, CFG_OPTIONAL) == true);
    update_install = (admcfg_bool("update_install", &err, CFG_OPTIONAL) == true);

    if (force_check) {
        update_in_progress = false;
        if (release_changed)
            lprintf("UPDATE: new GitHub release %s available (current %d.%d, new %d.%d)\n",
                    release.tag.c_str(), version_maj, version_min, pending_maj, pending_min);
        else
            lprintf("UPDATE: running the latest release (%s)\n", release.tag.c_str());

        if (report) report_result(conn);
        goto common_return;
    }
    else if (release_changed && !update_install && !force_build) {
        lprintf("UPDATE: new release %s available, automatic install disabled\n", release.tag.c_str());
        if (update_download) {
            lprintf("UPDATE: caching release package %s\n", release.filename.c_str());
            if (!update_dir_create() || !download_release(NULL, false, release)) {
                if (fail_reason == FAIL_NONE) fail_reason = FAIL_DOWNLOAD;
                lprintf("UPDATE: automatic release download failed\n");
            }
        }
    }
    else if (release_changed || force_build) {
        lprintf("UPDATE: installing GitHub release %s (%s)\n", release.tag.c_str(), release.filename.c_str());

        u4_t build_time = timer_sec();
        int status = update_build(conn, report, release);

        if (status) {
            lprintf("UPDATE: installation failed\n");
            if (force_build && report) report_result(conn);
            goto common_return;
        }

        lprintf("UPDATE: install staged in %d secs\n", timer_sec() - build_time);
        bool restart_now = force_build ? force_build_reboot : (admcfg_bool("update_reboot", &err, CFG_OPTIONAL) == true);
        if (restart_now) {
            lprintf("UPDATE: restarting OpenSDR to activate %s\n", release.tag.c_str());
            if (report) {
                update_in_progress = false;
                report_result(conn);
                report_progress(conn, "Update installed. Restarting OpenSDR...");
            }
            kiwi_msleep(500);
            kiwi_restart();
        } else {
            lprintf("UPDATE: update staged; restart server to activate %s\n", release.tag.c_str());
            if (report) {
                update_in_progress = false;
                report_result(conn);
                report_progress(conn, "Update installed. Restart OpenSDR to activate it.");
            }
        }
    }
    else {
        lprintf("UPDATE: current release is up to date (%s)\n", release.tag.c_str());
    }

common_return:
    if (file_auto_download_oneshot) {
        file_auto_download_oneshot = false;
        file_GET(TO_VOID_PARAM(FILE_DOWNLOAD_DIFF_RESTART));
    }

    if (conn) conn->update_check = WAIT_UNTIL_NO_USERS;
    requested_release_tag.clear();
    update_pending = update_task_running = update_in_progress = false;
}

void check_for_update(update_check_e type, conn_t* conn) {
#ifdef NATIVE_HARNESS
    const char* automatic = getenv("WEBSDR_UPDATE_AUTOMATIC");
    if (type == WAIT_UNTIL_NO_USERS && (automatic == NULL || strcmp(automatic, "1") != 0))
        return;
#endif

    bool force = (type != WAIT_UNTIL_NO_USERS);

    if (force) {
        lprintf("UPDATE: force %s by admin\n", (type == FORCE_CHECK) ? "update check" : "install");
        assert(conn != NULL);
        if (update_task_running) {
            lprintf("UPDATE: update task already running\n");
            report_result(conn);
            return;
        } else {
            conn->update_check = type;
        }
    }

    if (file_auto_download_check) {
        file_auto_download_oneshot = true;
        file_auto_download_check = false;
    }

    if ((force || (update_pending && rx_count_server_conns(EXTERNAL_ONLY) == 0)) && !update_task_running) {
        update_task_running = true;
        CreateTask(_update_task, TO_VOID_PARAM(conn), ADMIN_PRIORITY);
    }
}

void update_init()
{
    update_restart_required_refresh();
}

void update_start()
{
    next_update_check = timer_sec() + update_check_interval_s;
    update_pending = true;
    check_for_update(WAIT_UNTIL_NO_USERS, NULL);
}

void update_send_status(conn_t* conn)
{
    assert(conn != NULL);
    update_restart_required_refresh();
    report_result(conn);
}

static std::string json_escape(const std::string& s)
{
    std::string out;
    out.reserve(s.size() + 8);
    for (size_t i = 0; i < s.size(); i++) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c == '"' || c == '\\') { out.push_back('\\'); out.push_back(static_cast<char>(c)); }
        else if (c == '\n') out += "\\n";
        else if (c == '\r') {}
        else if (c == '\t') out.push_back(' ');
        else if (c >= 0x20) out.push_back(static_cast<char>(c));
    }
    return out;
}

void update_send_release_list(conn_t* conn)
{
    assert(conn != NULL);
    int status = -1;
    std::string url = update_api_base() + "/releases?per_page=10";
    kstr_t* raw = curl_get(url.c_str(), 20, &status);
    std::vector<release_t> list;
    if (raw == NULL || status != 0 || !github_parse_releases_json(kstr_sp(raw), true, &list)) {
        if (raw) kstr_free(raw);
        send_msg_encoded(conn, "MSG", "release_list_cb", "%s",
                         "{\"error\":\"Unable to retrieve GitHub releases list\"}");
        return;
    }
    kstr_free(raw);

    std::set<std::string> local_releases;
    std::string dir = update_dir();
    DIR* update_dp = opendir(dir.c_str());
    if (update_dp != NULL) {
        struct dirent* entry;
        while ((entry = readdir(update_dp)) != NULL) {
            std::string filename = entry->d_name;
            if (!is_safe_release_filename(filename)) continue;
            if (regular_file_exists(dir + "/" + filename)) local_releases.insert(filename);
        }
        closedir(update_dp);
    }

    std::string resp = "{\"local\":[";
    bool first = true;
    for (std::set<std::string>::const_iterator it = local_releases.begin(); it != local_releases.end(); ++it) {
        if (!first) resp += ",";
        resp += "\"" + json_escape(*it) + "\"";
        first = false;
    }
    resp += "],\"releases\":{";
    for (size_t i = 0; i < list.size(); i++) {
        const release_t& r = list[i];
        if (i > 0) resp += ",";
        resp += "\"" + json_escape(r.tag) + "\":{";
        resp += "\"date\":\"" + json_escape(r.date) + "\",";
        resp += "\"prerelease\":" + std::string(r.prerelease ? "true" : "false") + ",";
        resp += "\"downloads\":[{\"filename\":\"" + json_escape(r.filename) + "\"}],";
        resp += "\"changes\":[";
        // Split changelog by newlines
        size_t pos = 0;
        bool cfirst = true;
        while (pos < r.changes.size()) {
            size_t nl = r.changes.find('\n', pos);
            if (nl == std::string::npos) nl = r.changes.size();
            std::string line = r.changes.substr(pos, nl - pos);
            pos = nl + 1;
            if (line.empty()) continue;
            if (!cfirst) resp += ",";
            resp += "\"" + json_escape(line) + "\"";
            cfirst = false;
        }
        resp += "]}";
    }
    resp += "}}";

    send_msg_encoded(conn, "MSG", "release_list_cb", "%s", resp.c_str());
}

void update_install_release(const char* tag, bool reboot, conn_t* conn)
{
    assert(conn != NULL);
    if (!tag || !tag[0] || strlen(tag) > 63) {
        lprintf("UPDATE: invalid requested release tag\n");
        report_progress(conn, "Invalid release selection.");
        return;
    }
    for (const char* p = tag; *p != '\0'; p++) {
        unsigned char c = static_cast<unsigned char>(*p);
        if (!isalnum(c) && c != '.' && c != '-' && c != '_') {
            lprintf("UPDATE: invalid characters in release tag\n");
            report_progress(conn, "Invalid release selection.");
            return;
        }
    }

    requested_release_tag = tag;
    check_for_update(reboot ? FORCE_RELEASE_BUILD_REBOOT : FORCE_RELEASE_BUILD, conn);
}

void schedule_update(int min) {
    (void) min;
    u4_t now = timer_sec();
    if (next_update_check == 0 || now < next_update_check)
        return;

    lprintf("UPDATE: 24-hour check scheduled\n");
    next_update_check = now + update_check_interval_s;
    update_pending = true;
    check_for_update(WAIT_UNTIL_NO_USERS, NULL);
}
