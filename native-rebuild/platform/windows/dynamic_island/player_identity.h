#pragma once
#include <algorithm>
#include <cwctype>
#include <string>
#include <string_view>

namespace lume::platform::windows::music_player {
struct Identity {
    std::wstring_view name;
    std::wstring_view key;
    int priority = 0;
};

inline std::wstring Lower(std::wstring_view input) {
    std::wstring value(input);
    std::transform(value.begin(), value.end(), value.begin(), std::towlower);
    return value;
}

inline Identity Identify(std::wstring_view app) {
    const auto leaf = Lower(app.substr(app.find_last_of(L"\\/") + 1));
    const auto contains = [&](std::wstring_view key) { return leaf.find(key) != leaf.npos; };
    if (leaf.empty()) return {};
    for (const auto excluded : {
        L"wallpaper32", L"wallpaper64", L"lively", L"douyin", L"tiktok", L"weixin", L"wechat",
        L"bilibili", L"msedge", L"chrome", L"firefox", L"brave", L"opera", L"vivaldi", L"quark",
        L"360se", L"qqbrowser", L"qiyi", L"qqlive", L"youku", L"mgtv", L"jianying", L"vlc",
        L"mpv", L"kodi", L"obs64", L"obs32", L"plex.exe", L"plexmediaserver", L"potplayer",
        L"wmplayer", L"movies", L"zunevideo", L"discord", L"telegram", L"dingtalk", L"feishu",
        L"lark", L"tim.exe", L"qq.exe", L"tencent.qq!", L"tencent.qq_"})
        if (contains(excluded)) return {};

    struct Alias { std::wstring_view marker, key, name; };
    static constexpr Alias aliases[] = {
        {L"cloudmusic", L"cloudmusic", L"网易云音乐"}, {L"neteasecloud", L"cloudmusic", L"网易云音乐"},
        {L"网易云", L"cloudmusic", L"网易云音乐"}, {L"orpheus", L"cloudmusic", L"网易云音乐"},
        {L"betterncm", L"cloudmusic", L"网易云音乐"}, {L"qqmusic", L"qqmusic", L"QQ音乐"},
        {L"qq音乐", L"qqmusic", L"QQ音乐"}, {L"kugou", L"kugou", L"酷狗音乐"},
        {L"kgmusic", L"kugou", L"酷狗音乐"}, {L"kgconcept", L"kugou", L"酷狗音乐"},
        {L"酷狗", L"kugou", L"酷狗音乐"}, {L"kwmusic", L"kuwo", L"酷我音乐"},
        {L"kuwo", L"kuwo", L"酷我音乐"}, {L"kwplayer", L"kuwo", L"酷我音乐"},
        {L"酷我", L"kuwo", L"酷我音乐"}, {L"sodamusic", L"soda", L"汽水音乐"},
        {L"soda.exe", L"soda", L"汽水音乐"}, {L"qishui", L"soda", L"汽水音乐"},
        {L"com.luna.music", L"soda", L"汽水音乐"}, {L"bytedance.luna", L"soda", L"汽水音乐"},
        {L"汽水音乐", L"soda", L"汽水音乐"}, {L"lx-music", L"lx", L"洛雪音乐"},
        {L"lxmusic", L"lx", L"洛雪音乐"}, {L"cn.toside.music", L"lx", L"洛雪音乐"},
        {L"洛雪", L"lx", L"洛雪音乐"}, {L"落雪", L"lx", L"洛雪音乐"},
        {L"spotify", L"spotify", L"Spotify"}, {L"applemusic", L"apple", L"Apple Music"},
        {L"amplibraryagent", L"apple", L"Apple Music"}, {L"itunes", L"itunes", L"iTunes"},
        {L"foobar2000", L"foobar2000", L"foobar2000"}, {L"musicbee", L"musicbee", L"MusicBee"},
        {L"aimp", L"aimp", L"AIMP"}, {L"yesplay", L"yesplay", L"YesPlayMusic"},
        {L"cider", L"cider", L"Cider"}, {L"listen1", L"listen1", L"Listen 1"},
        {L"saltplayer", L"saltplayer", L"椒盐音乐"}, {L"椒盐音乐", L"saltplayer", L"椒盐音乐"},
        {L"music.ui", L"windows", L"媒体播放器"}, {L"zunemusic", L"windows", L"媒体播放器"},
        {L"groovemusic", L"windows", L"媒体播放器"}, {L"microsoft.media.player", L"windows", L"媒体播放器"},
        {L"migu", L"migu", L"咪咕音乐"}, {L"咪咕音乐", L"migu", L"咪咕音乐"},
        {L"bodian", L"bodian", L"波点音乐"}, {L"波点音乐", L"bodian", L"波点音乐"},
        {L"qianqian", L"qianqian", L"千千音乐"}, {L"千千音乐", L"qianqian", L"千千音乐"},
        {L"amazonmusic", L"amazon", L"Amazon Music"}, {L"amazon music", L"amazon", L"Amazon Music"},
        {L"ytmusic", L"youtube", L"YouTube Music"}, {L"youtube-music", L"youtube", L"YouTube Music"},
        {L"streammusic", L"streammusic", L"音流"}, {L"音流", L"streammusic", L"音流"}
    };
    for (const auto& entry : aliases)
        if (contains(entry.marker)) return {entry.name, entry.key, 2};
    for (std::wstring_view key : {
        L"dopamine", L"zyplayer", L"tidal", L"deezer", L"roon", L"audirvana", L"hiby", L"feeluown",
        L"moekoe", L"alger", L"musicfree", L"splayer", L"spotube", L"harmonoid", L"strawberry",
        L"clementine", L"winamp", L"mediamonkey", L"feishin", L"musicfox", L"plexamp", L"sonixd",
        L"navidrome", L"nplayer"})
        if (contains(key)) return {key, key, 2};
    if (contains(L"netease")) return {L"网易云音乐", L"cloudmusic", 2};
    for (const auto key : {L"music", L"audio", L"hifi", L"flac", L"fm.", L"音乐"})
        if (contains(key)) return {{}, {}, 1};
    return {};
}

inline int Rank(Identity player, bool playing, bool current, bool selected) {
    if (!player.priority) return 0;
    return (playing ? 16 : 0) + player.priority * 4 + (selected ? 2 : 0) + (current ? 1 : 0);
}
}
