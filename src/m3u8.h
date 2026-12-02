#pragma once
#include "common.h"

struct M3U8Variant {
    std::wstring url;
    int bandwidth = 0;
    std::wstring resolution;
    std::wstring codecs;
    std::wstring audioGroup;
};
struct M3U8Media {
    std::wstring type;       // AUDIO / VIDEO / SUBTITLES / CLOSED-CAPTIONS
    std::wstring groupId;
    std::wstring name;
    std::wstring language;
    std::wstring uri;
    bool isDefault = false;
    bool autoSelect = false;
};
struct M3U8Key {
    std::wstring method;   // NONE / AES-128 / SAMPLE-AES
    std::wstring uri;
    std::vector<uint8_t> iv;
    bool hasIv = false;
};
struct M3U8Map {
    std::wstring uri;
    int64_t rangeStart = -1;
    int64_t rangeEnd = -1;
    bool present = false;
};
struct M3U8Segment {
    std::wstring url;
    std::wstring localPath;
    double duration = 0;
    int64_t sequence = 0;
    M3U8Key key;
    M3U8Map map;
    int64_t rangeStart = -1;
    int64_t rangeEnd = -1;
    bool discontinuity = false;
};
struct M3U8Playlist {
    bool master = false;
    std::vector<M3U8Variant> variants;
    std::vector<M3U8Media> media;
    std::vector<M3U8Segment> segments;
    std::wstring baseUrl;
    double targetDuration = 0;
    bool endList = false;
};
bool ParseM3U8Text(const std::string& utf8, const std::wstring& baseUrl, M3U8Playlist& out, std::wstring& err);
// #EXT-X-MEDIA 中与所选码流 AUDIO 组匹配的第一条独立音轨；没有则返回 nullptr。
const M3U8Media* SelectAudioMedia(const M3U8Playlist& playlist, const M3U8Variant& variant);
std::wstring NormalizeM3U8Url(const std::wstring& base, const std::wstring& rel);
