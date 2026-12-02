#include "m3u8.h"
#include <cwctype>
#include <sstream>

static std::wstring Unquote(const std::wstring& s) {
    std::wstring t = TrimW(s);
    if (t.size() >= 2 && ((t.front() == L'"' && t.back() == L'"') || (t.front() == L'\'' && t.back() == L'\'')))
        return t.substr(1, t.size() - 2);
    return t;
}
static std::map<std::wstring, std::wstring> ParseAttrs(const std::wstring& s) {
    std::map<std::wstring, std::wstring> out;
    std::wstring cur;
    bool quote = false;
    wchar_t q = 0;
    std::vector<std::wstring> parts;
    for (wchar_t c : s) {
        if (quote) {
            cur.push_back(c);
            if (c == q) quote = false;
        } else if (c == L'"' || c == L'\'') {
            quote = true; q = c; cur.push_back(c);
        } else if (c == L',') {
            parts.push_back(cur); cur.clear();
        } else cur.push_back(c);
    }
    parts.push_back(cur);
    for (auto& p : parts) {
        size_t eq = p.find(L'=');
        if (eq == std::wstring::npos) continue;
        std::wstring k = ToLowerW(TrimW(p.substr(0, eq)));
        std::wstring v = Unquote(p.substr(eq + 1));
        out[k] = v;
    }
    return out;
}
static bool ParseHexBytes(const std::wstring& s, std::vector<uint8_t>& out) {
    std::wstring t = TrimW(s);
    if (t.size() >= 2 && (t[0] == L'0') && (t[1] == L'x' || t[1] == L'X')) t = t.substr(2);
    if (t.size() % 2) t = L"0" + t;
    out.clear();
    for (size_t i = 0; i + 1 < t.size(); i += 2) {
        wchar_t a = t[i], b = t[i + 1];
        auto hv = [](wchar_t c)->int {
            if (c >= L'0' && c <= L'9') return c - L'0';
            if (c >= L'a' && c <= L'f') return c - L'a' + 10;
            if (c >= L'A' && c <= L'F') return c - L'A' + 10;
            return -1;
        };
        int x = hv(a), y = hv(b);
        if (x < 0 || y < 0) return false;
        out.push_back((uint8_t)((x << 4) | y));
    }
    return true;
}
static bool ParseRange(const std::wstring& s, int64_t& start, int64_t& end) {
    std::wstring t = TrimW(s);
    size_t at = t.find(L'@');
    if (at == std::wstring::npos) {
        start = -1; end = _wtoi64(t.c_str()) - 1;
        return end >= 0;
    }
    start = _wtoi64(t.substr(at + 1).c_str());
    end = start + _wtoi64(t.substr(0, at).c_str()) - 1;
    return start >= 0 && end >= start;
}
static M3U8Key ParseKey(const std::wstring& line) {
    M3U8Key k;
    auto a = ParseAttrs(line);
    auto it = a.find(L"method");
    if (it != a.end()) k.method = ToLowerW(it->second);
    it = a.find(L"uri");
    if (it != a.end()) k.uri = Unquote(it->second);
    it = a.find(L"iv");
    if (it != a.end() && !it->second.empty()) k.hasIv = ParseHexBytes(it->second, k.iv);
    if (k.method == L"none") { k.method.clear(); k.uri.clear(); k.hasIv = false; k.iv.clear(); }
    return k;
}
static M3U8Map ParseMap(const std::wstring& line) {
    M3U8Map m;
    auto a = ParseAttrs(line);
    auto it = a.find(L"uri");
    if (it != a.end()) m.uri = Unquote(it->second);
    it = a.find(L"byterange");
    if (it != a.end()) {
        int64_t st = -1, en = -1;
        if (ParseRange(it->second, st, en)) { m.rangeStart = st; m.rangeEnd = en; }
    }
    m.present = !m.uri.empty();
    return m;
}

bool ParseM3U8Text(const std::string& utf8, const std::wstring& baseUrl, M3U8Playlist& out, std::wstring& err) {
    out = M3U8Playlist{};
    out.baseUrl = baseUrl;
    std::wstring text = Utf8ToWide(utf8);
    if (!text.empty() && text[0] == 0xFEFF) text.erase(0, 1);
    std::vector<std::wstring> lines;
    std::wstring cur;
    for (wchar_t c : text) {
        if (c == L'\r') continue;
        if (c == L'\n') { lines.push_back(cur); cur.clear(); }
        else cur.push_back(c);
    }
    if (!cur.empty()) lines.push_back(cur);
    if (lines.empty()) { err = L"M3U8文件为空"; return false; }
    std::wstring first = TrimW(lines[0]);
    if (first.find(L"#EXTM3U") == std::wstring::npos) { err = L"M3U8文件无效"; return false; }

    M3U8Key currentKey;
    M3U8Map currentMap;
    int64_t pendingRangeStart = -1, pendingRangeEnd = -1;
    int64_t lastRangeEnd = -1;
    double pendingDuration = 0;
    bool pendingDiscontinuity = false;
    std::wstring pendingVariantUri;
    int pendingBandwidth = 0;
    std::wstring pendingResolution, pendingCodecs, pendingAudioGroup;
    std::wstring localBase = baseUrl;

    for (size_t i = 0; i < lines.size(); ++i) {
        std::wstring line = TrimW(lines[i]);
        if (line.empty()) continue;
        if (line.rfind(L"#EXTM3U", 0) == 0) continue;
        if (line.rfind(L"#YUMING|", 0) == 0) {
            std::wstring b = TrimW(line.substr(8));
            if (!b.empty()) { localBase = b; out.baseUrl = b; }
            continue;
        }
        if (line.rfind(L"#EXT-X-STREAM-INF:", 0) == 0) {
            auto a = ParseAttrs(line.substr(18));
            auto it = a.find(L"bandwidth");
            pendingBandwidth = it != a.end() ? _wtoi(it->second.c_str()) : 0;
            it = a.find(L"resolution");
            pendingResolution = it != a.end() ? it->second : L"";
            it = a.find(L"codecs");
            pendingCodecs = it != a.end() ? it->second : L"";
            it = a.find(L"audio");
            pendingAudioGroup = it != a.end() ? it->second : L"";
            continue;
        }
        if (line.rfind(L"#EXT-X-I-FRAME-STREAM-INF:", 0) == 0) continue;
        if (line.rfind(L"#EXT-X-MEDIA:", 0) == 0) {
            auto a = ParseAttrs(line.substr(13));
            M3U8Media m;
            auto it = a.find(L"type");
            if (it != a.end()) m.type = ToLowerW(TrimW(it->second));
            it = a.find(L"group-id");
            if (it != a.end()) m.groupId = TrimW(it->second);
            it = a.find(L"name");
            if (it != a.end()) m.name = TrimW(it->second);
            it = a.find(L"language");
            if (it != a.end()) m.language = TrimW(it->second);
            it = a.find(L"uri");
            if (it != a.end()) m.uri = TrimW(it->second);
            it = a.find(L"default");
            if (it != a.end()) m.isDefault = (_wcsicmp(TrimW(it->second).c_str(), L"YES") == 0);
            it = a.find(L"autoselect");
            if (it != a.end()) m.autoSelect = (_wcsicmp(TrimW(it->second).c_str(), L"YES") == 0);
            if (m.type == L"audio" && !m.uri.empty()) out.media.push_back(m);
            continue;
        }
        if (line.rfind(L"#EXT-X-KEY:", 0) == 0) {
            currentKey = ParseKey(line.substr(11));
            continue;
        }
        if (line.rfind(L"#EXT-X-MAP:", 0) == 0) {
            currentMap = ParseMap(line.substr(11));
            continue;
        }
        if (line.rfind(L"#EXT-X-BYTERANGE:", 0) == 0) {
            ParseRange(line.substr(17), pendingRangeStart, pendingRangeEnd);
            if (pendingRangeStart < 0) {
                int64_t len = pendingRangeEnd + 1;
                pendingRangeStart = lastRangeEnd >= 0 ? lastRangeEnd + 1 : 0;
                pendingRangeEnd = pendingRangeStart + len - 1;
            }
            lastRangeEnd = pendingRangeEnd;
            continue;
        }
        if (line.rfind(L"#EXTINF:", 0) == 0) {
            std::wstring v = line.substr(8);
            size_t comma = v.find(L',');
            if (comma != std::wstring::npos) v = v.substr(0, comma);
            pendingDuration = _wtof(v.c_str());
            continue;
        }
        if (line == L"#EXT-X-DISCONTINUITY") { pendingDiscontinuity = true; continue; }
        if (line == L"#EXT-X-ENDLIST") { out.endList = true; continue; }
        if (line.rfind(L"#EXT-X-TARGETDURATION:", 0) == 0) {
            out.targetDuration = _wtof(line.substr(22).c_str());
            continue;
        }
        if (line[0] == L'#') continue;

        // URI line
        std::wstring uri = line;
        if (!pendingVariantUri.empty() || pendingBandwidth > 0) {
            M3U8Variant v;
            v.url = ResolveUrl(localBase, uri);
            v.bandwidth = pendingBandwidth;
            v.resolution = pendingResolution;
            v.codecs = pendingCodecs;
            v.audioGroup = pendingAudioGroup;
            out.variants.push_back(v);
            pendingVariantUri.clear();
            pendingBandwidth = 0;
            pendingResolution.clear();
            pendingCodecs.clear();
            pendingAudioGroup.clear();
            continue;
        }
        M3U8Segment seg;
        seg.duration = pendingDuration;
        seg.sequence = (int64_t)out.segments.size();
        seg.key = currentKey;
        seg.map = currentMap;
        seg.rangeStart = pendingRangeStart;
        seg.rangeEnd = pendingRangeEnd;
        seg.discontinuity = pendingDiscontinuity;
        if (uri.rfind(L"file@", 0) == 0) {
            seg.localPath = uri.substr(5);
            seg.url = seg.localPath;
        } else {
            seg.url = ResolveUrl(localBase, uri);
            if (localBase.find(L"://") == std::wstring::npos) {
                // local playlist: use local path
                seg.localPath = seg.url;
            }
        }
        out.segments.push_back(seg);
        pendingDuration = 0;
        pendingRangeStart = pendingRangeEnd = -1;
        pendingDiscontinuity = false;
    }
    out.master = !out.variants.empty();
    if (out.master) {
        // keep variants; media segments empty
    } else if (out.segments.empty()) {
        err = L"M3U8无效或没有分片";
        return false;
    }
    return true;
}

std::wstring NormalizeM3U8Url(const std::wstring& base, const std::wstring& rel) {
    return ResolveUrl(base, rel);
}

const M3U8Media* SelectAudioMedia(const M3U8Playlist& playlist, const M3U8Variant& variant) {
    const M3U8Media* first = nullptr;
    const M3U8Media* defaultTrack = nullptr;
    for (auto& m : playlist.media) {
        if (m.type != L"audio" || m.uri.empty()) continue;
        if (!variant.audioGroup.empty() && m.groupId != variant.audioGroup) continue;
        if (!first) first = &m;
        if (m.isDefault && !defaultTrack) defaultTrack = &m;
    }
    if (defaultTrack) return defaultTrack;
    if (first) return first;
    // 部分片源的 STREAM-INF 没写 AUDIO 属性，此时取任意一条独立音轨。
    if (variant.audioGroup.empty()) {
        for (auto& m : playlist.media) {
            if (m.type == L"audio" && !m.uri.empty()) return &m;
        }
    }
    return nullptr;
}
