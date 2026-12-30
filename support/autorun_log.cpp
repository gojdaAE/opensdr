#include "autorun_log.h"
#include "kiwi.h"
#include "config.h"
#include "cfg.h"
#include "FT8.h"
#include "wspr.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace {

constexpr size_t kMaxEntries = 2000;

struct BotSlot {
    bool active = false;
    int rx_chan = -1;
    std::string proto;
    std::string name;
    std::string band;
    double dial_khz = 0.0;
    bool preemptible = false;
    u4_t decoded = 0;
    u4_t uploaded = 0;
    int64_t started_ts = 0;
    int64_t last_spot_ts = 0;
};

struct LogEntry {
    uint64_t id = 0;
    int64_t ts = 0;
    std::string utc;
    std::string kind;    // "spot" | "upload" | "system" | "error"
    std::string proto;   // "FT8" | "FT4" | "FST4W" | "WSPR" | "IWBP"
    int rx_chan = -1;
    std::string band;
    double dial_khz = 0.0;
    double freq_khz = 0.0;
    std::string call;
    std::string call_to;
    std::string grid;
    float snr = 0.0f;
    float dt = 0.0f;
    int km = 0;
    int pwr = 0;
    bool uploaded = false;
    std::string msg;
};

std::mutex g_mtx;
std::deque<LogEntry> g_entries;
BotSlot g_bots[MAX_RX_CHANS];
uint64_t g_next_id = 1;
size_t g_writes_since_compact = 0;
bool g_initialized = false;

std::string format_utc(int64_t ts) {
    time_t t = static_cast<time_t>(ts);
    struct tm tm_utc;
#ifdef _WIN32
    gmtime_s(&tm_utc, &t);
#else
    gmtime_r(&t, &tm_utc);
#endif
    char buf[32];
    snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d",
        tm_utc.tm_year + 1900, tm_utc.tm_mon + 1, tm_utc.tm_mday,
        tm_utc.tm_hour, tm_utc.tm_min, tm_utc.tm_sec);
    return std::string(buf);
}

std::string safe_str(const char* s) {
    return s ? std::string(s) : std::string();
}

void append_json_escaped(std::string& out, const std::string& s) {
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b";  break;
            case '\f': out += "\\f";  break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (c < 0x20) {
                    char tmp[8];
                    snprintf(tmp, sizeof(tmp), "\\u%04x", (unsigned)c);
                    out += tmp;
                } else {
                    out.push_back((char)c);
                }
        }
    }
    out.push_back('"');
}

void append_csv_field(std::string& out, const std::string& s) {
    bool need_q = false;
    for (char c : s) {
        if (c == ',' || c == '"' || c == '\n' || c == '\r') {
            need_q = true;
            break;
        }
    }
    if (!need_q) {
        out += s;
        return;
    }
    out.push_back('"');
    for (char c : s) {
        if (c == '"') out += "\"\"";
        else out.push_back(c);
    }
    out.push_back('"');
}

std::string serialize_entry_json(const LogEntry& e) {
    std::string s;
    s.reserve(256);
    char num[128];

    snprintf(num, sizeof(num), "{\"id\":%llu,\"ts\":%lld,\"utc\":",
        (unsigned long long)e.id, (long long)e.ts);
    s += num;
    append_json_escaped(s, e.utc);
    s += ",\"kind\":";
    append_json_escaped(s, e.kind);
    s += ",\"proto\":";
    append_json_escaped(s, e.proto);
    snprintf(num, sizeof(num), ",\"rx_chan\":%d,\"band\":", e.rx_chan);
    s += num;
    append_json_escaped(s, e.band);

    double dial = std::isfinite(e.dial_khz) ? e.dial_khz : 0.0;
    double freq = std::isfinite(e.freq_khz) ? e.freq_khz : 0.0;
    float snr = std::isfinite(e.snr) ? e.snr : 0.0f;
    float dt = std::isfinite(e.dt) ? e.dt : 0.0f;
    snprintf(num, sizeof(num), ",\"dial_khz\":%.3f,\"freq_khz\":%.3f,\"call\":", dial, freq);
    s += num;
    append_json_escaped(s, e.call);
    s += ",\"call_to\":";
    append_json_escaped(s, e.call_to);
    s += ",\"grid\":";
    append_json_escaped(s, e.grid);
    snprintf(num, sizeof(num), ",\"snr\":%.1f,\"dt\":%.2f,\"km\":%d,\"pwr\":%d,\"uploaded\":%s,\"msg\":",
        snr, dt, e.km, e.pwr, e.uploaded ? "true" : "false");
    s += num;
    append_json_escaped(s, e.msg);
    s.push_back('}');
    return s;
}

std::string log_file_path() {
    return std::string(DIR_CFG) + "/autorun_log.jsonl";
}

// Simple line parser for our own JSONL lines (keys written by serialize_entry_json)
bool extract_json_str(const std::string& line, const char* key, std::string& out) {
    std::string needle = std::string("\"") + key + "\":\"";
    size_t pos = line.find(needle);
    if (pos == std::string::npos) return false;
    pos += needle.size();
    out.clear();
    while (pos < line.size()) {
        char c = line[pos++];
        if (c == '"') return true;
        if (c == '\\' && pos < line.size()) {
            char n = line[pos++];
            if (n == '"' || n == '\\' || n == '/') out.push_back(n);
            else if (n == 'n') out.push_back('\n');
            else if (n == 'r') out.push_back('\r');
            else if (n == 't') out.push_back('\t');
            else out.push_back(n);
        } else {
            out.push_back(c);
        }
    }
    return false;
}

bool extract_json_num(const std::string& line, const char* key, double& out) {
    std::string needle = std::string("\"") + key + "\":";
    size_t pos = line.find(needle);
    if (pos == std::string::npos) return false;
    pos += needle.size();
    const char* start = line.c_str() + pos;
    char* end = NULL;
    out = strtod(start, &end);
    return end != start;
}

bool extract_json_bool(const std::string& line, const char* key, bool& out) {
    std::string needle = std::string("\"") + key + "\":";
    size_t pos = line.find(needle);
    if (pos == std::string::npos) return false;
    pos += needle.size();
    if (line.compare(pos, 4, "true") == 0) { out = true; return true; }
    if (line.compare(pos, 5, "false") == 0) { out = false; return true; }
    return false;
}

void persist_entry_locked(const LogEntry& e) {
    const std::string path = log_file_path();
    g_writes_since_compact++;
    if (g_writes_since_compact >= 250) {
        g_writes_since_compact = 0;
        FILE* f = fopen(path.c_str(), "wb");
        if (f) {
            for (const auto& item : g_entries) {
                std::string line = serialize_entry_json(item);
                fwrite(line.data(), 1, line.size(), f);
                fputc('\n', f);
            }
            fclose(f);
        }
        return;
    }

    FILE* f = fopen(path.c_str(), "ab");
    if (f) {
        std::string line = serialize_entry_json(e);
        fwrite(line.data(), 1, line.size(), f);
        fputc('\n', f);
        fclose(f);
    }
}

void push_entry_locked(LogEntry&& e) {
    e.id = g_next_id++;
    if (e.ts == 0) e.ts = (int64_t)time(NULL);
    if (e.utc.empty()) e.utc = format_utc(e.ts);
    g_entries.push_back(e);
    while (g_entries.size() > kMaxEntries) {
        g_entries.pop_front();
    }
    persist_entry_locked(g_entries.back());
}

std::string query_param(const char* qs, const char* key) {
    if (!qs || !key) return "";
    size_t klen = strlen(key);
    const char* p = qs;
    while (*p) {
        const char* amp = strchr(p, '&');
        size_t len = amp ? (size_t)(amp - p) : strlen(p);
        if (len > klen && strncmp(p, key, klen) == 0 && p[klen] == '=') {
            return std::string(p + klen + 1, len - klen - 1);
        }
        if (!amp) break;
        p = amp + 1;
    }
    return "";
}

} // namespace

void autorun_log_init() {
    std::lock_guard<std::mutex> lk(g_mtx);
    if (g_initialized) return;
    g_initialized = true;

    const std::string path = log_file_path();
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return;

    char buf[4096];
    while (fgets(buf, sizeof(buf), f)) {
        std::string line(buf);
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r'))
            line.pop_back();
        if (line.size() < 10 || line.front() != '{') continue;

        LogEntry e;
        double num = 0.0;
        if (extract_json_num(line, "ts", num)) e.ts = (int64_t)num;
        extract_json_str(line, "utc", e.utc);
        extract_json_str(line, "kind", e.kind);
        extract_json_str(line, "proto", e.proto);
        if (extract_json_num(line, "rx_chan", num)) e.rx_chan = (int)num;
        extract_json_str(line, "band", e.band);
        if (extract_json_num(line, "dial_khz", num)) e.dial_khz = num;
        if (extract_json_num(line, "freq_khz", num)) e.freq_khz = num;
        extract_json_str(line, "call", e.call);
        extract_json_str(line, "call_to", e.call_to);
        extract_json_str(line, "grid", e.grid);
        if (extract_json_num(line, "snr", num)) e.snr = (float)num;
        if (extract_json_num(line, "dt", num)) e.dt = (float)num;
        if (extract_json_num(line, "km", num)) e.km = (int)num;
        if (extract_json_num(line, "pwr", num)) e.pwr = (int)num;
        extract_json_bool(line, "uploaded", e.uploaded);
        extract_json_str(line, "msg", e.msg);

        if (e.kind.empty()) continue;
        if (e.utc.empty() && e.ts > 0) e.utc = format_utc(e.ts);
        e.id = g_next_id++;
        g_entries.push_back(std::move(e));
        while (g_entries.size() > kMaxEntries) {
            g_entries.pop_front();
        }
    }
    fclose(f);
}

void autorun_log_bot_status_update(
    int rx_chan,
    bool active,
    const char* proto,
    const char* name,
    const char* band,
    double dial_khz,
    bool preemptible,
    u4_t decoded,
    u4_t uploaded) {
    if (rx_chan < 0 || rx_chan >= MAX_RX_CHANS) return;
    std::lock_guard<std::mutex> lk(g_mtx);
    BotSlot& b = g_bots[rx_chan];
    if (!active) {
        b.active = false;
        b.rx_chan = -1;
        return;
    }
    bool was_active = b.active && b.name == safe_str(name);
    b.active = true;
    b.rx_chan = rx_chan;
    b.proto = safe_str(proto);
    b.name = safe_str(name);
    b.band = safe_str(band);
    b.dial_khz = dial_khz;
    b.preemptible = preemptible;
    if (!was_active) {
        b.started_ts = (int64_t)time(NULL);
        b.last_spot_ts = 0;
        b.decoded = decoded;
        b.uploaded = uploaded;
    } else {
        if (decoded > b.decoded) b.decoded = decoded;
        if (uploaded > b.uploaded) b.uploaded = uploaded;
    }
}

void autorun_log_bot_inc(int rx_chan, bool uploaded) {
    if (rx_chan < 0 || rx_chan >= MAX_RX_CHANS) return;
    std::lock_guard<std::mutex> lk(g_mtx);
    BotSlot& b = g_bots[rx_chan];
    if (!b.active) return;
    b.decoded++;
    if (uploaded) b.uploaded++;
    b.last_spot_ts = (int64_t)time(NULL);
}

void autorun_log_spot(
    const char* proto,
    int rx_chan,
    const char* band,
    double dial_khz,
    double freq_khz,
    const char* call,
    const char* call_to,
    const char* grid,
    float snr,
    float dt,
    int km,
    int pwr,
    bool uploaded,
    const char* msg) {
    std::lock_guard<std::mutex> lk(g_mtx);
    LogEntry e;
    e.ts = (int64_t)time(NULL);
    e.utc = format_utc(e.ts);
    e.kind = "spot";
    e.proto = safe_str(proto);
    e.rx_chan = rx_chan;
    e.band = safe_str(band);
    e.dial_khz = dial_khz;
    e.freq_khz = freq_khz;
    e.call = safe_str(call);
    e.call_to = safe_str(call_to);
    e.grid = safe_str(grid);
    e.snr = snr;
    e.dt = dt;
    e.km = km;
    e.pwr = pwr;
    e.uploaded = uploaded;
    e.msg = safe_str(msg);
    push_entry_locked(std::move(e));
}

void autorun_log_event(
    const char* kind,
    const char* proto,
    int rx_chan,
    const char* band,
    double dial_khz,
    const char* msg) {
    std::lock_guard<std::mutex> lk(g_mtx);
    LogEntry e;
    e.ts = (int64_t)time(NULL);
    e.utc = format_utc(e.ts);
    e.kind = (kind && *kind) ? std::string(kind) : std::string("system");
    e.proto = safe_str(proto);
    e.rx_chan = rx_chan;
    e.band = safe_str(band);
    e.dial_khz = dial_khz;
    e.freq_khz = dial_khz;
    e.msg = safe_str(msg);
    push_entry_locked(std::move(e));
}

void autorun_log_clear() {
    std::lock_guard<std::mutex> lk(g_mtx);
    g_entries.clear();
    g_writes_since_compact = 0;
    const std::string path = log_file_path();
    FILE* f = fopen(path.c_str(), "wb");
    if (f) fclose(f);
}

char* autorun_log_alloc_json(const char* query_string) {
    const std::string q_proto = query_param(query_string, "proto");
    const std::string q_kind = query_param(query_string, "kind");
    const std::string q_band = query_param(query_string, "band");
    const std::string q_limit_s = query_param(query_string, "limit");
    size_t limit = 500;
    if (!q_limit_s.empty()) {
        int v = atoi(q_limit_s.c_str());
        if (v > 0 && v <= (int)kMaxEntries) limit = (size_t)v;
    }

    int64_t now_ts = (int64_t)time(NULL);
    std::string out;
    out.reserve(32768);

    std::lock_guard<std::mutex> lk(g_mtx);

    char tmp[256];
    snprintf(tmp, sizeof(tmp), "{\"server_utc\":%lld,\"reporter\":{\"ft8_call\":", (long long)now_ts);
    out += tmp;
    append_json_escaped(out, safe_str(ft8_conf.rcall));
    out += ",\"ft8_grid\":";
    append_json_escaped(out, safe_str(ft8_conf.rgrid));
    snprintf(tmp, sizeof(tmp), ",\"ft8_configured\":%d,\"wspr_call\":", ft8_conf.num_autorun);
    out += tmp;
    append_json_escaped(out, safe_str(wspr_c.rcall));
    out += ",\"wspr_grid\":";
    append_json_escaped(out, safe_str(wspr_c.rgrid));
    snprintf(tmp, sizeof(tmp), ",\"wspr_configured\":%d},\"bots\":[", wspr_c.num_autorun);
    out += tmp;

    bool first_bot = true;
    for (int ch = 0; ch < MAX_RX_CHANS; ch++) {
        const BotSlot& b = g_bots[ch];
        if (!b.active) continue;
        if (!first_bot) out.push_back(',');
        first_bot = false;
        snprintf(tmp, sizeof(tmp), "{\"rx_chan\":%d,\"proto\":", b.rx_chan);
        out += tmp;
        append_json_escaped(out, b.proto);
        out += ",\"name\":";
        append_json_escaped(out, b.name);
        out += ",\"band\":";
        append_json_escaped(out, b.band);
        snprintf(tmp, sizeof(tmp), ",\"dial_khz\":%.3f,\"preempt\":%s,\"decoded\":%u,\"uploaded\":%u,\"started_ts\":%lld,\"last_spot_ts\":%lld}",
            b.dial_khz, b.preemptible ? "true" : "false",
            (unsigned)b.decoded, (unsigned)b.uploaded,
            (long long)b.started_ts, (long long)b.last_spot_ts);
        out += tmp;
    }

    // Aggregate stats across all buffered entries
    size_t total_spots = 0, spots_1h = 0, spots_24h = 0, total_uploads = 0;
    int best_dx_km = 0;
    std::string best_dx_call, best_dx_band, best_dx_proto;
    std::set<std::string> unique_calls;
    std::set<std::string> bands_seen;
    std::map<std::string, size_t> by_proto;

    for (const auto& e : g_entries) {
        if (!e.band.empty()) bands_seen.insert(e.band);
        if (e.kind == "spot") {
            total_spots++;
            if (now_ts - e.ts <= 3600) spots_1h++;
            if (now_ts - e.ts <= 86400) spots_24h++;
            if (e.uploaded) total_uploads++;
            if (!e.call.empty()) unique_calls.insert(e.call);
            if (!e.proto.empty()) by_proto[e.proto]++;
            if (e.km > best_dx_km) {
                best_dx_km = e.km;
                best_dx_call = e.call;
                best_dx_band = e.band;
                best_dx_proto = e.proto;
            }
        }
    }

    snprintf(tmp, sizeof(tmp),
        "],\"stats\":{\"total_entries\":%zu,\"total_spots\":%zu,\"spots_1h\":%zu,\"spots_24h\":%zu,"
        "\"unique_calls\":%zu,\"total_uploads\":%zu,\"best_dx_km\":%d,\"best_dx_call\":",
        g_entries.size(), total_spots, spots_1h, spots_24h,
        unique_calls.size(), total_uploads, best_dx_km);
    out += tmp;
    append_json_escaped(out, best_dx_call);
    out += ",\"best_dx_band\":";
    append_json_escaped(out, best_dx_band);
    out += ",\"best_dx_proto\":";
    append_json_escaped(out, best_dx_proto);
    out += ",\"by_proto\":{";
    bool first_p = true;
    for (const auto& kv : by_proto) {
        if (!first_p) out.push_back(',');
        first_p = false;
        append_json_escaped(out, kv.first);
        snprintf(tmp, sizeof(tmp), ":%zu", kv.second);
        out += tmp;
    }
    out += "},\"bands\":[";
    bool first_b = true;
    for (const auto& bname : bands_seen) {
        if (!first_b) out.push_back(',');
        first_b = false;
        append_json_escaped(out, bname);
    }
    out += "]},\"entries\":[";

    bool first_e = true;
    size_t emitted = 0;
    for (auto it = g_entries.rbegin(); it != g_entries.rend(); ++it) {
        const LogEntry& e = *it;
        if (!q_proto.empty() && q_proto != "ALL" && e.proto != q_proto) continue;
        if (!q_kind.empty() && q_kind != "ALL" && e.kind != q_kind) continue;
        if (!q_band.empty() && q_band != "ALL" && e.band != q_band) continue;
        if (!first_e) out.push_back(',');
        first_e = false;
        out += serialize_entry_json(e);
        emitted++;
        if (emitted >= limit) break;
    }
    out += "]}";

    return strdup(out.c_str());
}

char* autorun_log_alloc_csv() {
    std::lock_guard<std::mutex> lk(g_mtx);
    std::string out = "id,utc,kind,proto,rx_chan,band,dial_khz,freq_khz,call,call_to,grid,snr_db,dt_sec,km,pwr_dbm,uploaded,msg\n";
    out.reserve(g_entries.size() * 96 + 128);
    char num[128];
    for (auto it = g_entries.rbegin(); it != g_entries.rend(); ++it) {
        const LogEntry& e = *it;
        snprintf(num, sizeof(num), "%llu,", (unsigned long long)e.id);
        out += num;
        append_csv_field(out, e.utc); out.push_back(',');
        append_csv_field(out, e.kind); out.push_back(',');
        append_csv_field(out, e.proto); out.push_back(',');
        snprintf(num, sizeof(num), "%d,", e.rx_chan);
        out += num;
        append_csv_field(out, e.band); out.push_back(',');
        snprintf(num, sizeof(num), "%.3f,%.3f,", e.dial_khz, e.freq_khz);
        out += num;
        append_csv_field(out, e.call); out.push_back(',');
        append_csv_field(out, e.call_to); out.push_back(',');
        append_csv_field(out, e.grid); out.push_back(',');
        snprintf(num, sizeof(num), "%.1f,%.2f,%d,%d,%d,",
            e.snr, e.dt, e.km, e.pwr, e.uploaded ? 1 : 0);
        out += num;
        append_csv_field(out, e.msg);
        out.push_back('\n');
    }
    return strdup(out.c_str());
}
