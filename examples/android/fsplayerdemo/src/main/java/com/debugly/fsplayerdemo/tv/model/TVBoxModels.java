package com.debugly.fsplayerdemo.tv.model;

import android.text.TextUtils;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.Serializable;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.List;

public final class TVBoxModels {

    private TVBoxModels() {
    }

    public static String safeString(JSONObject obj, String key) {
        if (obj == null || key == null || obj.isNull(key)) {
            return "";
        }
        Object val = obj.opt(key);
        if (val == null) {
            return "";
        }
        return String.valueOf(val).trim();
    }

    public static class RepoItem implements Serializable {
        public String name = "";
        public String url = "";

        public RepoItem() {
        }

        public RepoItem(String name, String url) {
            this.name = name != null ? name : "";
            this.url = url != null ? url : "";
        }
    }

    public static class Site implements Serializable {
        public String key = "";
        public String name = "";
        public int type = 1; // 0: XML, 1: JSON CMS, 3: Spider/JS
        public String api = "";
        public boolean searchable = true;
        public String ext = "";
        // Optional inline data for static/local MacCMS JSON files (like IPTV-udpxy.json)
        public transient List<Category> inlineCategories;
        public transient List<VodItem> inlineVods;

        public boolean isJsonSupported() {
            if (inlineCategories != null || inlineVods != null) {
                return true;
            }
            if (type == 1) {
                return !TextUtils.isEmpty(api);
            }
            return (type == 0 || type == 1)
                    && (api.startsWith("http://") || api.startsWith("https://")
                    || api.startsWith("/") || api.startsWith("file://"));
        }
    }

    public static class LiveSource implements Serializable {
        public String name = "";
        public String url = "";

        public LiveSource() {
        }

        public LiveSource(String name, String url) {
            this.name = name != null ? name : "";
            this.url = url != null ? url : "";
        }
    }

    public static class Category implements Serializable {
        public String typeId = "";
        public String typePid = "0";
        public String typeName = "";

        public Category() {
        }

        public Category(String typeId, String typePid, String typeName) {
            this.typeId = typeId != null ? typeId : "";
            this.typePid = !TextUtils.isEmpty(typePid) ? typePid : "0";
            this.typeName = typeName != null ? typeName : "";
        }
    }

    public static class PlayEpisode implements Serializable {
        public String title = "";
        public String url = "";

        public PlayEpisode() {
        }

        public PlayEpisode(String title, String url) {
            this.title = title != null ? title : "";
            this.url = url != null ? url : "";
        }
    }

    public static class PlaySource implements Serializable {
        public String sourceName = "";
        public List<PlayEpisode> episodes = new ArrayList<>();
    }

    public static class VodItem implements Serializable {
        public String vodId = "";
        public String vodName = "";
        public String vodPic = "";
        public String vodRemarks = "";
        public String typeId = "";
        public String typeName = "";
        public String vodYear = "";
        public String vodArea = "";
        public String vodActor = "";
        public String vodDirector = "";
        public String vodContent = "";
        public List<PlaySource> playSources = new ArrayList<>();
        public String siteKey = "";

        public static VodItem fromJson(JSONObject dict, String siteKey) {
            VodItem item = new VodItem();
            if (dict == null) {
                return item;
            }
            item.vodId = safeString(dict, "vod_id");
            item.vodName = safeString(dict, "vod_name");
            item.vodPic = safeString(dict, "vod_pic");
            item.vodRemarks = safeString(dict, "vod_remarks");
            item.typeId = safeString(dict, "type_id");
            item.typeName = safeString(dict, "type_name");
            item.vodYear = safeString(dict, "vod_year");
            item.vodArea = safeString(dict, "vod_area");
            item.vodActor = safeString(dict, "vod_actor");
            item.vodDirector = safeString(dict, "vod_director");
            item.siteKey = siteKey != null ? siteKey : "";

            String rawContent = safeString(dict, "vod_content");
            if (!TextUtils.isEmpty(rawContent)) {
                String cleaned = rawContent.replaceAll("<[^>]+>", "")
                        .replace("&nbsp;", " ")
                        .replace("&quot;", "\"")
                        .replace("&amp;", "&")
                        .trim();
                item.vodContent = cleaned;
            }

            String playFrom = safeString(dict, "vod_play_from");
            String playUrl = safeString(dict, "vod_play_url");
            item.playSources = parsePlayFrom(playFrom, playUrl);
            return item;
        }

        public static List<PlaySource> parsePlayFrom(String playFrom, String playUrl) {
            List<PlaySource> sources = new ArrayList<>();
            if (TextUtils.isEmpty(playUrl)) {
                return sources;
            }

            String[] fromParts = !TextUtils.isEmpty(playFrom) ? playFrom.split("\\$\\$\\$") : new String[0];
            String[] urlGroups = playUrl.split("\\$\\$\\$");

            for (int i = 0; i < urlGroups.length; i++) {
                String groupStr = urlGroups[i];
                String sourceName = (i < fromParts.length && !TextUtils.isEmpty(fromParts[i].trim()))
                        ? fromParts[i].trim()
                        : ("线路 " + (i + 1));

                String[] epParts = groupStr.split("#");
                List<PlayEpisode> episodes = new ArrayList<>();
                for (int j = 0; j < epParts.length; j++) {
                    String epStr = epParts[j] != null ? epParts[j].trim() : "";
                    if (epStr.isEmpty()) {
                        continue;
                    }
                    int sep = epStr.indexOf('$');
                    PlayEpisode ep = new PlayEpisode();
                    if (sep >= 0) {
                        ep.title = epStr.substring(0, sep).trim();
                        ep.url = epStr.substring(sep + 1).trim();
                    } else {
                        ep.title = "第 " + (j + 1) + " 集";
                        ep.url = epStr;
                    }
                    if (TextUtils.isEmpty(ep.title)) {
                        ep.title = "第 " + (j + 1) + " 集";
                    }
                    if (!TextUtils.isEmpty(ep.url)) {
                        episodes.add(ep);
                    }
                }

                if (!episodes.isEmpty()) {
                    PlaySource src = new PlaySource();
                    src.sourceName = sourceName;
                    src.episodes = episodes;
                    sources.add(src);
                }
            }

            // Sort play sources so direct m3u8/mp4 lines come before web /share/ lines
            Collections.sort(sources, new Comparator<PlaySource>() {
                @Override
                public int compare(PlaySource a, PlaySource b) {
                    boolean aIsDirect = isDirectSource(a);
                    boolean bIsDirect = isDirectSource(b);
                    if (aIsDirect != bIsDirect) {
                        return aIsDirect ? -1 : 1;
                    }
                    return 0;
                }

                private boolean isDirectSource(PlaySource s) {
                    String nameLower = s.sourceName != null ? s.sourceName.toLowerCase() : "";
                    String firstUrl = (!s.episodes.isEmpty() && s.episodes.get(0).url != null)
                            ? s.episodes.get(0).url.toLowerCase()
                            : "";
                    return nameLower.contains("m3u8")
                            || firstUrl.contains(".m3u8")
                            || firstUrl.contains(".mp4")
                            || firstUrl.contains("/rtp/")
                            || firstUrl.contains("/udp/");
                }
            });

            return sources;
        }
    }

    public static class TVBoxConfig implements Serializable {
        public String sourceUrl = "";
        public String title = "";
        public List<RepoItem> repos = new ArrayList<>();
        public List<Site> sites = new ArrayList<>();
        public List<LiveSource> lives = new ArrayList<>();

        public boolean isMultiRepo() {
            return repos != null && !repos.isEmpty() && (sites == null || sites.isEmpty());
        }
    }

    public static class SubscriptionEntry implements Serializable {
        public String name = "";
        public String url = "";

        public SubscriptionEntry(String name, String url) {
            this.name = name != null ? name : "";
            this.url = url != null ? url : "";
        }
    }

    public static class PlaylistItemMeta implements Serializable {
        public String url = "";
        public String title = "";
        public String logo = "";
        public String group = "";
        public boolean isLive = false;

        public PlaylistItemMeta() {
        }

        public PlaylistItemMeta(String url, String title, String logo, String group, boolean isLive) {
            this.url = url != null ? url : "";
            this.title = title != null ? title : "";
            this.logo = logo != null ? logo : "";
            this.group = group != null ? group : "";
            this.isLive = isLive;
        }
    }
}
