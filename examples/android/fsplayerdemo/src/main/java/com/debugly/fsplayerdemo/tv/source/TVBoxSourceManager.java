package com.debugly.fsplayerdemo.tv.source;

import android.annotation.SuppressLint;
import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.text.TextUtils;
import android.util.Base64;
import android.util.LruCache;
import android.widget.ImageView;

import com.debugly.fsplayerdemo.tv.model.TVBoxModels;
import com.debugly.fsplayerdemo.tv.model.TVBoxModels.Category;
import com.debugly.fsplayerdemo.tv.model.TVBoxModels.LiveSource;
import com.debugly.fsplayerdemo.tv.model.TVBoxModels.PlaylistItemMeta;
import com.debugly.fsplayerdemo.tv.model.TVBoxModels.PlayEpisode;
import com.debugly.fsplayerdemo.tv.model.TVBoxModels.PlaySource;
import com.debugly.fsplayerdemo.tv.model.TVBoxModels.RepoItem;
import com.debugly.fsplayerdemo.tv.model.TVBoxModels.Site;
import com.debugly.fsplayerdemo.tv.model.TVBoxModels.SubscriptionEntry;
import com.debugly.fsplayerdemo.tv.model.TVBoxModels.TVBoxConfig;
import com.debugly.fsplayerdemo.tv.model.TVBoxModels.VodItem;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URI;
import java.net.URL;
import java.net.URLEncoder;
import java.nio.charset.StandardCharsets;
import java.security.SecureRandom;
import java.security.cert.X509Certificate;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

import javax.net.ssl.HostnameVerifier;
import javax.net.ssl.HttpsURLConnection;
import javax.net.ssl.SSLContext;
import javax.net.ssl.SSLSession;
import javax.net.ssl.SSLSocketFactory;
import javax.net.ssl.TrustManager;
import javax.net.ssl.X509TrustManager;

public class TVBoxSourceManager {

    private static final String PREFS_NAME = "aura_tvbox_prefs_v1";
    private static final String KEY_SAVED_SUBSCRIPTIONS = "aura_tvbox_subscriptions_v1";
    private static final String KEY_ACTIVE_SUBSCRIPTION = "aura_tvbox_active_url_v1";
    private static final String KEY_ACTIVE_SUBSCRIPTIONS = "aura_tvbox_active_urls_v1";
    private static final String KEY_ACTIVE_SITE_KEY = "aura_tvbox_active_site_key_v1";

    private static final int MAX_SHARE_PAGE_BYTES = 512 * 1024;
    private static final String USER_AGENT =
            "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/126.0.0.0 Safari/537.36";

    public interface ConfigCallback {
        void onResult(TVBoxConfig config, Exception error);
    }

    public interface HomeCallback {
        void onResult(List<Category> categories, List<VodItem> vods, Exception error);
    }

    public interface VodListCallback {
        void onResult(List<VodItem> vods, int pageCount, Exception error);
    }

    public interface VodDetailCallback {
        void onResult(VodItem detail, Exception error);
    }

    public interface ResolveUrlCallback {
        void onResolved(String playableUrl);
    }

    private static volatile TVBoxSourceManager sInstance;

    private final Context mAppContext;
    private final SharedPreferences mPrefs;
    private final Handler mMainHandler = new Handler(Looper.getMainLooper());
    private final ExecutorService mNetExecutor = Executors.newCachedThreadPool();
    private final ExecutorService mImageExecutor = Executors.newFixedThreadPool(4);
    private final LruCache<String, Bitmap> mImageCache;
    private final AtomicInteger mConfigLoadToken = new AtomicInteger(0);

    private TVBoxConfig mCurrentConfig;
    private Site mCurrentSite;

    private static SSLSocketFactory sTrustAllSslFactory;

    public static TVBoxSourceManager getInstance(Context context) {
        if (sInstance == null) {
            synchronized (TVBoxSourceManager.class) {
                if (sInstance == null) {
                    sInstance = new TVBoxSourceManager(context.getApplicationContext());
                }
            }
        }
        return sInstance;
    }

    private TVBoxSourceManager(Context appContext) {
        mAppContext = appContext;
        mPrefs = appContext.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE);
        int maxMem = (int) (Runtime.getRuntime().maxMemory() / 1024);
        int cacheSize = Math.max(4 * 1024, maxMem / 8);
        mImageCache = new LruCache<String, Bitmap>(cacheSize) {
            @Override
            protected int sizeOf(String key, Bitmap value) {
                return value.getByteCount() / 1024;
            }
        };
    }

    public TVBoxConfig getCurrentConfig() {
        return mCurrentConfig;
    }

    public Site getCurrentSite() {
        return mCurrentSite;
    }

    public void selectSite(Site site) {
        mCurrentSite = site;
        if (site != null && !TextUtils.isEmpty(site.key)) {
            mPrefs.edit().putString(KEY_ACTIVE_SITE_KEY, site.key).apply();
        }
    }

    // ==================== HTTP / SSL Helper (Android 6.0+ & NAS self-signed certs) ====================

    @SuppressLint({"TrustAllX509TrustManager", "CustomX509TrustManager", "BadHostnameVerifier"})
    private static synchronized SSLSocketFactory getTrustAllSslFactory() {
        if (sTrustAllSslFactory != null) {
            return sTrustAllSslFactory;
        }
        try {
            TrustManager[] trustAllCerts = new TrustManager[]{
                    new X509TrustManager() {
                        @Override
                        public void checkClientTrusted(X509Certificate[] chain, String authType) {
                        }

                        @Override
                        public void checkServerTrusted(X509Certificate[] chain, String authType) {
                        }

                        @Override
                        public X509Certificate[] getAcceptedIssuers() {
                            return new X509Certificate[0];
                        }
                    }
            };
            SSLContext sc = SSLContext.getInstance("TLS");
            sc.init(null, trustAllCerts, new SecureRandom());
            sTrustAllSslFactory = sc.getSocketFactory();
        } catch (Exception ignored) {
        }
        return sTrustAllSslFactory;
    }

    @SuppressLint("BadHostnameVerifier")
    public static HttpURLConnection openHttpConnection(URL url, int connectTimeoutMs, int readTimeoutMs) throws Exception {
        HttpURLConnection conn = (HttpURLConnection) url.openConnection();
        conn.setConnectTimeout(connectTimeoutMs);
        conn.setReadTimeout(readTimeoutMs);
        conn.setInstanceFollowRedirects(true);
        conn.setRequestProperty("User-Agent", USER_AGENT);
        conn.setRequestProperty("Accept", "application/json, text/plain, */*");
        if (conn instanceof HttpsURLConnection) {
            HttpsURLConnection https = (HttpsURLConnection) conn;
            SSLSocketFactory factory = getTrustAllSslFactory();
            if (factory != null) {
                https.setSSLSocketFactory(factory);
            }
            https.setHostnameVerifier(new HostnameVerifier() {
                @Override
                public boolean verify(String hostname, SSLSession session) {
                    return true;
                }
            });
        }
        return conn;
    }

    // ==================== Subscriptions Persistence ====================

    public List<SubscriptionEntry> getSavedSubscriptions() {
        List<SubscriptionEntry> result = new ArrayList<>();
        String raw = mPrefs.getString(KEY_SAVED_SUBSCRIPTIONS, null);
        if (TextUtils.isEmpty(raw)) {
            return result;
        }
        try {
            JSONArray arr = new JSONArray(raw);
            for (int i = 0; i < arr.length(); i++) {
                JSONObject o = arr.optJSONObject(i);
                if (o != null) {
                    String name = o.optString("name", "");
                    String url = o.optString("url", "");
                    if (!TextUtils.isEmpty(url)) {
                        result.add(new SubscriptionEntry(name, url));
                    }
                }
            }
        } catch (Exception ignored) {
        }
        return result;
    }

    private void persistSavedSubscriptions(List<SubscriptionEntry> list) {
        JSONArray arr = new JSONArray();
        for (SubscriptionEntry entry : list) {
            try {
                JSONObject o = new JSONObject();
                o.put("name", entry.name);
                o.put("url", entry.url);
                arr.put(o);
            } catch (Exception ignored) {
            }
        }
        mPrefs.edit().putString(KEY_SAVED_SUBSCRIPTIONS, arr.toString()).apply();
    }

    public String getActiveSubscriptionUrl() {
        return mPrefs.getString(KEY_ACTIVE_SUBSCRIPTION, null);
    }

    public List<String> getActiveSubscriptionUrls() {
        List<String> clean = new ArrayList<>();
        String raw = mPrefs.getString(KEY_ACTIVE_SUBSCRIPTIONS, null);
        if (!TextUtils.isEmpty(raw)) {
            try {
                JSONArray arr = new JSONArray(raw);
                for (int i = 0; i < arr.length(); i++) {
                    String u = arr.optString(i, "").trim();
                    if (!u.isEmpty() && !clean.contains(u)) {
                        clean.add(u);
                    }
                }
            } catch (Exception ignored) {
            }
        }
        if (!clean.isEmpty()) {
            return clean;
        }
        String single = getActiveSubscriptionUrl();
        if (!TextUtils.isEmpty(single)) {
            clean.add(single.trim());
        }
        return clean;
    }

    public void setActiveSubscriptionUrls(List<String> urls) {
        List<String> deduped = new ArrayList<>();
        if (urls != null) {
            for (String u : urls) {
                String t = u != null ? u.trim() : "";
                if (!t.isEmpty() && !deduped.contains(t)) {
                    deduped.add(t);
                }
            }
        }
        JSONArray arr = new JSONArray();
        for (String u : deduped) {
            arr.put(u);
        }
        SharedPreferences.Editor editor = mPrefs.edit();
        editor.putString(KEY_ACTIVE_SUBSCRIPTIONS, arr.toString());
        if (!deduped.isEmpty()) {
            editor.putString(KEY_ACTIVE_SUBSCRIPTION, deduped.get(deduped.size() - 1));
        } else {
            editor.remove(KEY_ACTIVE_SUBSCRIPTION);
        }
        editor.apply();
    }

    public void appendActiveSubscriptionUrl(String url) {
        String trimmed = url != null ? url.trim() : "";
        if (trimmed.isEmpty()) {
            return;
        }
        List<String> urls = new ArrayList<>(getActiveSubscriptionUrls());
        if (!urls.contains(trimmed)) {
            urls.add(trimmed);
        }
        setActiveSubscriptionUrls(urls);
    }

    public void removeActiveSubscriptionUrl(String url) {
        String trimmed = url != null ? url.trim() : "";
        if (trimmed.isEmpty()) {
            return;
        }
        List<String> urls = new ArrayList<>(getActiveSubscriptionUrls());
        urls.remove(trimmed);
        setActiveSubscriptionUrls(urls);
        if (urls.isEmpty()) {
            mCurrentConfig = null;
            mCurrentSite = null;
        }
    }

    public void clearActiveSubscriptions() {
        setActiveSubscriptionUrls(new ArrayList<String>());
        mCurrentConfig = null;
        mCurrentSite = null;
    }

    public void saveSubscription(String name, String url) {
        String trimmedUrl = url != null ? url.trim() : "";
        if (trimmedUrl.isEmpty()) {
            return;
        }
        String displayName = name != null ? name.trim() : "";
        if (displayName.isEmpty()) {
            displayName = guessTitleFromUrl(trimmedUrl);
        }

        List<SubscriptionEntry> list = getSavedSubscriptions();
        int existingIdx = -1;
        for (int i = 0; i < list.size(); i++) {
            if (trimmedUrl.equals(list.get(i).url)) {
                existingIdx = i;
                break;
            }
        }
        SubscriptionEntry entry = new SubscriptionEntry(displayName, trimmedUrl);
        if (existingIdx >= 0) {
            list.set(existingIdx, entry);
        } else {
            list.add(0, entry);
        }
        persistSavedSubscriptions(list);
        mPrefs.edit().putString(KEY_ACTIVE_SUBSCRIPTION, trimmedUrl).apply();
    }

    public void removeSubscriptionWithUrl(String url) {
        String trimmed = url != null ? url.trim() : "";
        List<SubscriptionEntry> list = getSavedSubscriptions();
        for (int i = list.size() - 1; i >= 0; i--) {
            if (trimmed.equals(list.get(i).url)) {
                list.remove(i);
            }
        }
        persistSavedSubscriptions(list);
        if (trimmed.equals(getActiveSubscriptionUrl())) {
            String nextUrl = !list.isEmpty() ? list.get(0).url : null;
            if (nextUrl != null) {
                mPrefs.edit().putString(KEY_ACTIVE_SUBSCRIPTION, nextUrl).apply();
            } else {
                mPrefs.edit().remove(KEY_ACTIVE_SUBSCRIPTION).apply();
            }
        }
    }

    private static String guessTitleFromUrl(String url) {
        try {
            if (url.startsWith("/") || url.startsWith("file://")) {
                File f = new File(url.startsWith("file://") ? Uri.parse(url).getPath() : url);
                if (!TextUtils.isEmpty(f.getName())) {
                    return f.getName();
                }
            }
            Uri u = Uri.parse(url);
            if (!TextUtils.isEmpty(u.getHost())) {
                return u.getHost();
            }
            if (!TextUtils.isEmpty(u.getLastPathSegment())) {
                return u.getLastPathSegment();
            }
        } catch (Exception ignored) {
        }
        return "自定义源";
    }

    // ==================== Lenient JSON Preprocessor ====================

    public static String stripCommentsFromJsonString(String input) {
        if (TextUtils.isEmpty(input)) {
            return input;
        }
        int len = input.length();
        StringBuilder out = new StringBuilder(len);
        boolean inString = false;
        boolean escaped = false;
        int i = 0;

        while (i < len) {
            char c = input.charAt(i);
            if (inString) {
                out.append(c);
                if (escaped) {
                    escaped = false;
                } else if (c == '\\') {
                    escaped = true;
                } else if (c == '"') {
                    inString = false;
                }
                i++;
                continue;
            }

            if (c == '"') {
                inString = true;
                out.append(c);
                i++;
                continue;
            }

            if (c == '/' && i + 1 < len && input.charAt(i + 1) == '/') {
                i += 2;
                while (i < len) {
                    char nc = input.charAt(i);
                    if (nc == '\n' || nc == '\r') {
                        out.append(nc);
                        i++;
                        break;
                    }
                    i++;
                }
                continue;
            }

            if (c == '/' && i + 1 < len && input.charAt(i + 1) == '*') {
                i += 2;
                while (i + 1 < len) {
                    if (input.charAt(i) == '*' && input.charAt(i + 1) == '/') {
                        i += 2;
                        break;
                    }
                    i++;
                }
                continue;
            }

            out.append(c);
            i++;
        }
        return out.toString();
    }

    public static JSONObject parseLenientJsonData(byte[] data) throws Exception {
        if (data == null || data.length == 0) {
            throw new Exception("返回内容为空");
        }
        String rawStr = new String(data, StandardCharsets.UTF_8);
        if (rawStr.startsWith("\uFEFF")) {
            rawStr = rawStr.substring(1);
        }

        try {
            return new JSONObject(rawStr);
        } catch (Exception ignored) {
        }

        int starIdx = rawStr.indexOf("**");
        if (starIdx >= 0 && starIdx < 64) {
            String b64 = rawStr.substring(starIdx + 2).trim();
            try {
                byte[] decoded = Base64.decode(b64, Base64.DEFAULT);
                if (decoded != null && decoded.length > 0) {
                    String decodedStr = new String(decoded, StandardCharsets.UTF_8).trim();
                    if (!decodedStr.isEmpty()) {
                        rawStr = decodedStr;
                    }
                }
            } catch (Exception ignored) {
            }
        }

        String cleaned = stripCommentsFromJsonString(rawStr).trim();
        return new JSONObject(cleaned);
    }

    // ==================== Config Loading & Multi-Source Merging ====================

    public static TVBoxConfig mergeConfig(TVBoxConfig incoming, TVBoxConfig existing) {
        if (existing == null) {
            return incoming;
        }
        if (incoming == null) {
            return existing;
        }

        TVBoxConfig merged = new TVBoxConfig();
        merged.sourceUrl = !TextUtils.isEmpty(incoming.sourceUrl) ? incoming.sourceUrl : existing.sourceUrl;
        merged.title = !TextUtils.isEmpty(existing.title) ? existing.title : incoming.title;

        // 1. Merge repos (dedupe by url)
        Set<String> seenRepoUrls = new HashSet<>();
        for (RepoItem r : existing.repos) {
            if (!TextUtils.isEmpty(r.url) && seenRepoUrls.add(r.url)) {
                merged.repos.add(r);
            }
        }
        for (RepoItem r : incoming.repos) {
            if (!TextUtils.isEmpty(r.url) && seenRepoUrls.add(r.url)) {
                merged.repos.add(r);
            }
        }

        // 2. Merge sites (dedupe by api + name)
        Set<String> seenSiteSigs = new HashSet<>();
        for (Site s : existing.sites) {
            String sig = (s.api != null ? s.api : "") + "|" + (s.name != null ? s.name : "");
            if (seenSiteSigs.add(sig)) {
                merged.sites.add(s);
            }
        }
        for (Site s : incoming.sites) {
            String sig = (s.api != null ? s.api : "") + "|" + (s.name != null ? s.name : "");
            if (seenSiteSigs.add(sig)) {
                merged.sites.add(s);
            }
        }

        // 3. Merge lives (dedupe by url)
        Set<String> seenLiveUrls = new HashSet<>();
        for (LiveSource l : existing.lives) {
            if (!TextUtils.isEmpty(l.url) && seenLiveUrls.add(l.url)) {
                merged.lives.add(l);
            }
        }
        for (LiveSource l : incoming.lives) {
            if (!TextUtils.isEmpty(l.url) && seenLiveUrls.add(l.url)) {
                merged.lives.add(l);
            }
        }

        return merged;
    }

    private byte[] readBytesFromUrlOrFile(String urlOrPath) throws Exception {
        if (urlOrPath.startsWith("/") || urlOrPath.startsWith("file://")) {
            String path = urlOrPath.startsWith("file://") ? Uri.parse(urlOrPath).getPath() : urlOrPath;
            File file = new File(path != null ? path : urlOrPath);
            if (!file.exists() || !file.canRead()) {
                throw new Exception("无法读取本地文件：" + urlOrPath);
            }
            try (InputStream in = new FileInputStream(file)) {
                return readAllBytes(in);
            }
        } else if (urlOrPath.startsWith("content://")) {
            try (InputStream in = mAppContext.getContentResolver().openInputStream(Uri.parse(urlOrPath))) {
                return readAllBytes(in);
            }
        } else {
            HttpURLConnection conn = openHttpConnection(new URL(urlOrPath), 15000, 25000);
            try {
                int code = conn.getResponseCode();
                if (code >= 400) {
                    throw new Exception("HTTP 错误 " + code);
                }
                try (InputStream in = conn.getInputStream()) {
                    return readAllBytes(in);
                }
            } finally {
                conn.disconnect();
            }
        }
    }

    private static byte[] readAllBytes(InputStream in) throws Exception {
        if (in == null) {
            return new byte[0];
        }
        ByteArrayOutputStream bos = new ByteArrayOutputStream();
        byte[] buf = new byte[8192];
        int n;
        while ((n = in.read(buf)) != -1) {
            bos.write(buf, 0, n);
        }
        return bos.toByteArray();
    }

    private TVBoxConfig fetchSingleConfigSync(String urlString) throws Exception {
        String trimmed = urlString != null ? urlString.trim() : "";
        if (trimmed.isEmpty()) {
            throw new Exception("请输入有效的 JSON 或 M3U 源地址");
        }

        boolean isLocalFile = trimmed.startsWith("/") || trimmed.startsWith("file://") || trimmed.startsWith("content://");

        // Support direct M3U playlist URL or file in Source Hub as both a live source and browsable IPTV channel site!
        if (M3UParser.isM3UUrl(trimmed)) {
            byte[] m3uBytes = readBytesFromUrlOrFile(trimmed);
            String m3uText = new String(m3uBytes, StandardCharsets.UTF_8);
            List<PlaylistItemMeta> channels = M3UParser.parseM3UContent(m3uText, trimmed, true);

            TVBoxConfig config = new TVBoxConfig();
            config.sourceUrl = trimmed;
            config.title = guessTitleFromUrl(trimmed);
            config.lives.add(new LiveSource(config.title, trimmed));

            if (!channels.isEmpty()) {
                Site m3uSite = buildInlineSiteFromM3UChannels(trimmed, config.title, channels);
                config.sites.add(m3uSite);
            }
            return config;
        }

        // Direct MacCMS API endpoint URL
        if (!isLocalFile && (trimmed.contains("api.php/provide/vod") || trimmed.contains("/provide/vod"))) {
            TVBoxConfig config = new TVBoxConfig();
            config.sourceUrl = trimmed;
            config.title = guessTitleFromUrl(trimmed);

            Site directSite = new Site();
            directSite.key = trimmed;
            directSite.name = config.title;
            directSite.type = 1;
            directSite.api = trimmed;
            directSite.searchable = true;
            config.sites.add(directSite);
            return config;
        }

        byte[] data = readBytesFromUrlOrFile(trimmed);

        // If raw content starts with #EXTM3U even without .m3u extension
        String headPreview = new String(data, 0, Math.min(data.length, 64), StandardCharsets.UTF_8).trim();
        if (headPreview.startsWith("#EXTM3U") || headPreview.startsWith("#EXTINF")) {
            String m3uText = new String(data, StandardCharsets.UTF_8);
            List<PlaylistItemMeta> channels = M3UParser.parseM3UContent(m3uText, trimmed, true);
            TVBoxConfig config = new TVBoxConfig();
            config.sourceUrl = trimmed;
            config.title = guessTitleFromUrl(trimmed);
            config.lives.add(new LiveSource(config.title, trimmed));
            if (!channels.isEmpty()) {
                config.sites.add(buildInlineSiteFromM3UChannels(trimmed, config.title, channels));
            }
            return config;
        }

        JSONObject dict = parseLenientJsonData(data);
        TVBoxConfig config = new TVBoxConfig();
        config.sourceUrl = trimmed;
        config.title = guessTitleFromUrl(trimmed);

        // 1. Multi-repo (影视仓 urls)
        JSONArray rawUrls = dict.optJSONArray("urls");
        if (rawUrls != null && rawUrls.length() > 0) {
            for (int i = 0; i < rawUrls.length(); i++) {
                JSONObject item = rawUrls.optJSONObject(i);
                if (item == null) continue;
                String u = TVBoxModels.safeString(item, "url");
                String n = TVBoxModels.safeString(item, "name");
                if (!u.isEmpty()) {
                    config.repos.add(new RepoItem(!n.isEmpty() ? n : u, u));
                }
            }
        }

        // 2. Sites (TVBox single-repo)
        JSONArray rawSites = dict.optJSONArray("sites");
        if (rawSites != null) {
            for (int i = 0; i < rawSites.length(); i++) {
                JSONObject item = rawSites.optJSONObject(i);
                if (item == null) continue;
                Site site = new Site();
                site.key = TVBoxModels.safeString(item, "key");
                site.name = TVBoxModels.safeString(item, "name");
                if (site.name.isEmpty()) {
                    site.name = site.key;
                }
                site.type = item.optInt("type", 1);
                site.api = TVBoxModels.safeString(item, "api");
                site.searchable = item.optInt("searchable", 1) != 0 && item.optBoolean("searchable", true);
                site.ext = TVBoxModels.safeString(item, "ext");
                if (!site.name.isEmpty() && !site.api.isEmpty()) {
                    config.sites.add(site);
                }
            }
        } else if (dict.optJSONArray("class") != null || dict.optJSONArray("list") != null) {
            Site directSite = new Site();
            directSite.key = trimmed;
            String msgTitle = TVBoxModels.safeString(dict, "msg");
            directSite.name = (!msgTitle.isEmpty() && !"ok".equalsIgnoreCase(msgTitle))
                    ? msgTitle
                    : (!config.title.isEmpty() ? config.title : "直连采集源");
            directSite.type = 1;
            directSite.api = trimmed;
            directSite.searchable = true;

            List<Category> inlineCats = new ArrayList<>();
            appendCategoriesFromJson(dict, inlineCats);
            List<VodItem> inlineVods = new ArrayList<>();
            JSONArray listArr = dict.optJSONArray("list");
            if (listArr != null) {
                for (int i = 0; i < listArr.length(); i++) {
                    JSONObject v = listArr.optJSONObject(i);
                    if (v != null) {
                        inlineVods.add(VodItem.fromJson(v, directSite.key));
                    }
                }
            }
            if (!inlineCats.isEmpty() || !inlineVods.isEmpty()) {
                directSite.inlineCategories = inlineCats;
                directSite.inlineVods = inlineVods;
            }
            config.sites.add(directSite);
        }

        // 3. Lives
        JSONArray rawLives = dict.optJSONArray("lives");
        if (rawLives != null) {
            for (int i = 0; i < rawLives.length(); i++) {
                JSONObject item = rawLives.optJSONObject(i);
                if (item == null) continue;
                String liveUrl = TVBoxModels.safeString(item, "url");
                String liveName = TVBoxModels.safeString(item, "name");
                if (!liveUrl.isEmpty()) {
                    config.lives.add(new LiveSource(!liveName.isEmpty() ? liveName : "直播源", liveUrl));
                }
            }
        }

        return config;
    }

    private Site buildInlineSiteFromM3UChannels(String sourceUrl, String title, List<PlaylistItemMeta> channels) {
        Site site = new Site();
        site.key = sourceUrl;
        site.name = !TextUtils.isEmpty(title) ? title : "IPTV 频道";
        site.type = 1;
        site.api = sourceUrl;
        site.searchable = true;

        Map<String, Integer> groupMap = new LinkedHashMap<>();
        List<Category> cats = new ArrayList<>();
        List<VodItem> vods = new ArrayList<>();

        int idx = 1;
        for (PlaylistItemMeta ch : channels) {
            String grp = !TextUtils.isEmpty(ch.group) ? ch.group : "默认频道";
            Integer typeId = groupMap.get(grp);
            if (typeId == null) {
                typeId = groupMap.size() + 1;
                groupMap.put(grp, typeId);
                cats.add(new Category(String.valueOf(typeId), "0", grp));
            }

            VodItem vod = new VodItem();
            vod.vodId = String.valueOf(idx++);
            vod.vodName = ch.title;
            vod.vodPic = ch.logo;
            vod.typeId = String.valueOf(typeId);
            vod.typeName = grp;
            vod.vodRemarks = grp;
            vod.siteKey = site.key;

            PlaySource ps = new PlaySource();
            ps.sourceName = "直播";
            ps.episodes.add(new PlayEpisode(ch.title, ch.url));
            vod.playSources.add(ps);

            vods.add(vod);
        }

        site.inlineCategories = cats;
        site.inlineVods = vods;
        return site;
    }

    private Site pickDefaultSiteFromConfig(TVBoxConfig config, TVBoxConfig incoming, Site existingSite) {
        if (config == null || config.sites.isEmpty()) {
            return null;
        }
        if (incoming != null) {
            for (Site s : incoming.sites) {
                if (s.isJsonSupported()) {
                    return s;
                }
            }
            if (existingSite != null && config.sites.contains(existingSite)) {
                return existingSite;
            }
        }

        String lastSiteKey = mPrefs.getString(KEY_ACTIVE_SITE_KEY, null);
        if (!TextUtils.isEmpty(lastSiteKey)) {
            for (Site s : config.sites) {
                if (lastSiteKey.equals(s.key)) {
                    return s;
                }
            }
        }
        for (Site s : config.sites) {
            if (s.isJsonSupported()) {
                return s;
            }
        }
        return config.sites.get(0);
    }

    public void loadConfigFromUrlString(String urlString, ConfigCallback callback) {
        loadConfigFromUrlString(urlString, false, callback);
    }

    public void loadConfigFromUrlString(final String urlString, final boolean append, final ConfigCallback callback) {
        final int token = mConfigLoadToken.incrementAndGet();
        final String trimmed = urlString != null ? urlString.trim() : "";

        mNetExecutor.execute(new Runnable() {
            @Override
            public void run() {
                try {
                    final TVBoxConfig incoming = fetchSingleConfigSync(trimmed);
                    mMainHandler.post(new Runnable() {
                        @Override
                        public void run() {
                            if (mConfigLoadToken.get() != token) {
                                return;
                            }
                            saveSubscription(incoming.title, trimmed);
                            TVBoxConfig finalConfig = incoming;
                            if (append && mCurrentConfig != null) {
                                finalConfig = mergeConfig(incoming, mCurrentConfig);
                                appendActiveSubscriptionUrl(trimmed);
                                mCurrentSite = pickDefaultSiteFromConfig(finalConfig, incoming, mCurrentSite);
                            } else {
                                List<String> single = new ArrayList<>();
                                single.add(trimmed);
                                setActiveSubscriptionUrls(single);
                                mCurrentSite = pickDefaultSiteFromConfig(finalConfig, null, null);
                            }
                            mCurrentConfig = finalConfig;
                            if (callback != null) {
                                callback.onResult(finalConfig, null);
                            }
                        }
                    });
                } catch (final Exception e) {
                    mMainHandler.post(new Runnable() {
                        @Override
                        public void run() {
                            if (mConfigLoadToken.get() != token) {
                                return;
                            }
                            if (callback != null) {
                                callback.onResult(null, e);
                            }
                        }
                    });
                }
            }
        });
    }

    public void loadConfigsFromUrlStrings(final List<String> urlStrings, final ConfigCallback callback) {
        final int token = mConfigLoadToken.incrementAndGet();
        final List<String> cleanUrls = new ArrayList<>();
        if (urlStrings != null) {
            for (String u : urlStrings) {
                String t = u != null ? u.trim() : "";
                if (!t.isEmpty() && !cleanUrls.contains(t)) {
                    cleanUrls.add(t);
                }
            }
        }
        if (cleanUrls.isEmpty()) {
            mMainHandler.post(new Runnable() {
                @Override
                public void run() {
                    if (callback != null) {
                        callback.onResult(null, new Exception("暂无已配置的影视源"));
                    }
                }
            });
            return;
        }

        mNetExecutor.execute(new Runnable() {
            @Override
            public void run() {
                TVBoxConfig merged = null;
                Exception lastErr = null;
                for (String u : cleanUrls) {
                    try {
                        TVBoxConfig cfg = fetchSingleConfigSync(u);
                        merged = mergeConfig(cfg, merged);
                    } catch (Exception e) {
                        lastErr = e;
                    }
                }
                final TVBoxConfig finalMerged = merged;
                final Exception finalErr = lastErr;
                mMainHandler.post(new Runnable() {
                    @Override
                    public void run() {
                        if (mConfigLoadToken.get() != token) {
                            return;
                        }
                        if (finalMerged == null) {
                            if (callback != null) {
                                callback.onResult(null, finalErr != null ? finalErr : new Exception("无法加载已保存的影视源"));
                            }
                            return;
                        }
                        mCurrentConfig = finalMerged;
                        mCurrentSite = pickDefaultSiteFromConfig(finalMerged, null, null);
                        if (callback != null) {
                            callback.onResult(finalMerged, null);
                        }
                    }
                });
            }
        });
    }

    // ==================== MacCMS API Requests ====================

    private String buildApiUrl(Site site, Map<String, String> params) {
        String apiStr = site != null && site.api != null ? site.api.trim() : "";
        if (apiStr.isEmpty()) {
            return "";
        }
        StringBuilder sb = new StringBuilder(apiStr);
        boolean hasQuery = apiStr.contains("?");
        for (Map.Entry<String, String> entry : params.entrySet()) {
            sb.append(hasQuery ? '&' : '?');
            hasQuery = true;
            try {
                sb.append(URLEncoder.encode(entry.getKey(), "UTF-8"))
                        .append('=')
                        .append(URLEncoder.encode(entry.getValue(), "UTF-8"));
            } catch (Exception ignored) {
            }
        }
        return sb.toString();
    }

    private void appendCategoriesFromJson(JSONObject json, List<Category> categories) {
        if (json == null) return;
        JSONArray clsArr = json.optJSONArray("class");
        if (clsArr == null) return;
        for (int i = 0; i < clsArr.length(); i++) {
            JSONObject c = clsArr.optJSONObject(i);
            if (c == null) continue;
            String typeId = TVBoxModels.safeString(c, "type_id");
            String typePid = TVBoxModels.safeString(c, "type_pid");
            String typeName = TVBoxModels.safeString(c, "type_name");
            if (!typeId.isEmpty() && !typeName.isEmpty()) {
                categories.add(new Category(typeId, typePid, typeName));
            }
        }
    }

    private static void sortLeafCategoriesFirst(List<Category> categories) {
        if (categories.size() <= 1) {
            return;
        }
        Set<String> parentIdsWithChildren = new HashSet<>();
        for (Category c : categories) {
            if (!TextUtils.isEmpty(c.typePid) && !"0".equals(c.typePid)) {
                parentIdsWithChildren.add(c.typePid);
            }
        }
        if (!parentIdsWithChildren.isEmpty() && categories.size() > parentIdsWithChildren.size()) {
            List<Category> leafFirst = new ArrayList<>();
            List<Category> parents = new ArrayList<>();
            for (Category c : categories) {
                if (parentIdsWithChildren.contains(c.typeId)) {
                    parents.add(c);
                } else {
                    leafFirst.add(c);
                }
            }
            leafFirst.addAll(parents);
            categories.clear();
            categories.addAll(leafFirst);
        }
    }

    public void fetchHomeForSite(final Site site, final HomeCallback callback) {
        if (site == null || !site.isJsonSupported()) {
            mMainHandler.post(new Runnable() {
                @Override
                public void run() {
                    if (callback != null) {
                        callback.onResult(
                                new ArrayList<Category>(),
                                new ArrayList<VodItem>(),
                                new Exception("当前站点为非标准 JSON 源（如 JAR/Spider），请切换到标准 JSON 采集站点")
                        );
                    }
                }
            });
            return;
        }

        // Fast-path for inline static MacCMS JSON or M3U site
        if (site.inlineCategories != null || site.inlineVods != null) {
            final List<Category> cats = site.inlineCategories != null
                    ? new ArrayList<>(site.inlineCategories)
                    : new ArrayList<Category>();
            final List<VodItem> vods = site.inlineVods != null
                    ? new ArrayList<>(site.inlineVods)
                    : new ArrayList<VodItem>();
            sortLeafCategoriesFirst(cats);
            mMainHandler.post(new Runnable() {
                @Override
                public void run() {
                    if (callback != null) {
                        callback.onResult(cats, vods, null);
                    }
                }
            });
            return;
        }

        mNetExecutor.execute(new Runnable() {
            @Override
            public void run() {
                final List<Category> categories = new ArrayList<>();
                List<VodItem> fallbackVods = new ArrayList<>();
                Exception listError = null;

                // 1. Fetch ac=list first
                try {
                    Map<String, String> listParams = new LinkedHashMap<>();
                    listParams.put("ac", "list");
                    byte[] listData = readBytesFromUrlOrFile(buildApiUrl(site, listParams));
                    JSONObject json = parseLenientJsonData(listData);
                    appendCategoriesFromJson(json, categories);
                    JSONArray arr = json.optJSONArray("list");
                    if (arr != null) {
                        for (int i = 0; i < arr.length(); i++) {
                            JSONObject v = arr.optJSONObject(i);
                            if (v != null) {
                                fallbackVods.add(VodItem.fromJson(v, site.key));
                            }
                        }
                    }
                } catch (Exception e) {
                    listError = e;
                }

                // 2. Fetch ac=videolist&pg=1 sequentially to avoid MacCMS anti-CC rate limit
                List<VodItem> vods = new ArrayList<>();
                Exception detailError = null;
                try {
                    Map<String, String> detailParams = new LinkedHashMap<>();
                    detailParams.put("ac", "videolist");
                    detailParams.put("pg", "1");
                    byte[] detailData = readBytesFromUrlOrFile(buildApiUrl(site, detailParams));
                    JSONObject json = parseLenientJsonData(detailData);
                    if (categories.isEmpty()) {
                        appendCategoriesFromJson(json, categories);
                    }
                    JSONArray arr = json.optJSONArray("list");
                    if (arr != null) {
                        for (int i = 0; i < arr.length(); i++) {
                            JSONObject v = arr.optJSONObject(i);
                            if (v != null) {
                                vods.add(VodItem.fromJson(v, site.key));
                            }
                        }
                    }
                } catch (Exception e) {
                    detailError = e;
                }

                if (vods.isEmpty() && !fallbackVods.isEmpty()) {
                    vods = fallbackVods;
                }

                sortLeafCategoriesFirst(categories);

                final List<VodItem> finalVods = vods;
                final Exception finalErr = (categories.isEmpty() && finalVods.isEmpty())
                        ? (detailError != null ? detailError : (listError != null ? listError : new Exception("站点未返回有效的 JSON 影片数据")))
                        : null;

                mMainHandler.post(new Runnable() {
                    @Override
                    public void run() {
                        if (callback != null) {
                            callback.onResult(categories, finalVods, finalErr);
                        }
                    }
                });
            }
        });
    }

    public void fetchCategory(final String typeId, final Site site, final int page, final VodListCallback callback) {
        if (site == null || !site.isJsonSupported()) {
            mMainHandler.post(new Runnable() {
                @Override
                public void run() {
                    if (callback != null) {
                        callback.onResult(new ArrayList<VodItem>(), 1, new Exception("当前站点不支持标准 JSON 采集请求"));
                    }
                }
            });
            return;
        }

        if (site.inlineVods != null) {
            final List<VodItem> filtered = new ArrayList<>();
            for (VodItem item : site.inlineVods) {
                if (TextUtils.isEmpty(typeId) || typeId.equals(item.typeId)) {
                    filtered.add(item);
                }
            }
            mMainHandler.post(new Runnable() {
                @Override
                public void run() {
                    if (callback != null) {
                        callback.onResult(filtered, 1, null);
                    }
                }
            });
            return;
        }

        mNetExecutor.execute(new Runnable() {
            @Override
            public void run() {
                try {
                    Map<String, String> params = new LinkedHashMap<>();
                    params.put("ac", "videolist");
                    params.put("pg", String.valueOf(Math.max(1, page)));
                    if (!TextUtils.isEmpty(typeId)) {
                        params.put("t", typeId);
                    }
                    byte[] data = readBytesFromUrlOrFile(buildApiUrl(site, params));
                    JSONObject json = parseLenientJsonData(data);
                    JSONArray list = json.optJSONArray("list");
                    if (list == null) {
                        throw new Exception("站点未返回有效的频道数据");
                    }
                    final List<VodItem> items = new ArrayList<>();
                    final int pageCount = Math.max(1, json.optInt("pagecount", 1));
                    for (int i = 0; i < list.length(); i++) {
                        JSONObject v = list.optJSONObject(i);
                        if (v != null) {
                            VodItem item = VodItem.fromJson(v, site.key);
                            if (TextUtils.isEmpty(typeId) || TextUtils.isEmpty(item.typeId) || typeId.equals(item.typeId)) {
                                items.add(item);
                            }
                        }
                    }
                    mMainHandler.post(new Runnable() {
                        @Override
                        public void run() {
                            if (callback != null) {
                                callback.onResult(items, pageCount, null);
                            }
                        }
                    });
                } catch (final Exception e) {
                    mMainHandler.post(new Runnable() {
                        @Override
                        public void run() {
                            if (callback != null) {
                                callback.onResult(new ArrayList<VodItem>(), 1, e);
                            }
                        }
                    });
                }
            }
        });
    }

    public void searchKeyword(final String keyword, final Site site, final int page, final VodListCallback callback) {
        if (site == null || !site.isJsonSupported()) {
            mMainHandler.post(new Runnable() {
                @Override
                public void run() {
                    if (callback != null) {
                        callback.onResult(new ArrayList<VodItem>(), 1, new Exception("当前站点不支持标准 JSON 搜索"));
                    }
                }
            });
            return;
        }

        if (site.inlineVods != null) {
            final List<VodItem> matched = new ArrayList<>();
            String kwLower = keyword != null ? keyword.trim().toLowerCase(Locale.US) : "";
            for (VodItem item : site.inlineVods) {
                if (kwLower.isEmpty()
                        || (item.vodName != null && item.vodName.toLowerCase(Locale.US).contains(kwLower))
                        || (item.typeName != null && item.typeName.toLowerCase(Locale.US).contains(kwLower))) {
                    matched.add(item);
                }
            }
            mMainHandler.post(new Runnable() {
                @Override
                public void run() {
                    if (callback != null) {
                        callback.onResult(matched, 1, null);
                    }
                }
            });
            return;
        }

        mNetExecutor.execute(new Runnable() {
            @Override
            public void run() {
                try {
                    Map<String, String> params = new LinkedHashMap<>();
                    params.put("ac", "videolist");
                    params.put("wd", keyword != null ? keyword : "");
                    params.put("pg", String.valueOf(Math.max(1, page)));
                    byte[] data = readBytesFromUrlOrFile(buildApiUrl(site, params));
                    JSONObject json = parseLenientJsonData(data);
                    final List<VodItem> items = new ArrayList<>();
                    final int pageCount = Math.max(1, json.optInt("pagecount", 1));
                    JSONArray list = json.optJSONArray("list");
                    if (list != null) {
                        for (int i = 0; i < list.length(); i++) {
                            JSONObject v = list.optJSONObject(i);
                            if (v != null) {
                                items.add(VodItem.fromJson(v, site.key));
                            }
                        }
                    }
                    mMainHandler.post(new Runnable() {
                        @Override
                        public void run() {
                            if (callback != null) {
                                callback.onResult(items, pageCount, null);
                            }
                        }
                    });
                } catch (final Exception e) {
                    mMainHandler.post(new Runnable() {
                        @Override
                        public void run() {
                            if (callback != null) {
                                callback.onResult(new ArrayList<VodItem>(), 1, e);
                            }
                        }
                    });
                }
            }
        });
    }

    public void fetchDetailForVodId(final String vodId, final Site site, final VodDetailCallback callback) {
        if (site == null || !site.isJsonSupported() || TextUtils.isEmpty(vodId)) {
            mMainHandler.post(new Runnable() {
                @Override
                public void run() {
                    if (callback != null) {
                        callback.onResult(null, null);
                    }
                }
            });
            return;
        }

        if (site.inlineVods != null) {
            VodItem found = null;
            for (VodItem item : site.inlineVods) {
                if (vodId.equals(item.vodId)) {
                    found = item;
                    break;
                }
            }
            final VodItem finalFound = found;
            mMainHandler.post(new Runnable() {
                @Override
                public void run() {
                    if (callback != null) {
                        callback.onResult(finalFound, null);
                    }
                }
            });
            return;
        }

        mNetExecutor.execute(new Runnable() {
            @Override
            public void run() {
                try {
                    Map<String, String> params = new LinkedHashMap<>();
                    params.put("ac", "videolist");
                    params.put("ids", vodId);
                    byte[] data = readBytesFromUrlOrFile(buildApiUrl(site, params));
                    JSONObject json = parseLenientJsonData(data);
                    VodItem detail = null;
                    JSONArray list = json.optJSONArray("list");
                    if (list != null && list.length() > 0) {
                        JSONObject first = list.optJSONObject(0);
                        if (first != null) {
                            detail = VodItem.fromJson(first, site.key);
                        }
                    }
                    final VodItem finalDetail = detail;
                    mMainHandler.post(new Runnable() {
                        @Override
                        public void run() {
                            if (callback != null) {
                                callback.onResult(finalDetail, null);
                            }
                        }
                    });
                } catch (final Exception e) {
                    mMainHandler.post(new Runnable() {
                        @Override
                        public void run() {
                            if (callback != null) {
                                callback.onResult(null, e);
                            }
                        }
                    });
                }
            }
        });
    }

    // ==================== Web Share Page M3U8 Resolver (Content-Type Prober) ====================

    public static boolean isDirectMediaStreamUrl(String urlString) {
        if (TextUtils.isEmpty(urlString)) {
            return false;
        }
        String lower = urlString.toLowerCase(Locale.US);
        String[] exts = new String[]{
                ".m3u8", ".mp4", ".flv", ".mkv", ".ts", ".mov",
                "rtmp://", "rtsp://", "rtp://", "udp://", "mms://",
                "/rtp/", "/udp/"
        };
        for (String ext : exts) {
            if (lower.contains(ext)) {
                return true;
            }
        }
        return false;
    }

    private static boolean isHtmlOrTextContentType(String contentType) {
        if (TextUtils.isEmpty(contentType)) {
            return false;
        }
        String mime = contentType.split(";")[0].trim().toLowerCase(Locale.US);
        return "text/html".equals(mime)
                || "application/xhtml+xml".equals(mime)
                || "text/plain".equals(mime);
    }

    private static final Pattern[] M3U8_PATTERNS = new Pattern[]{
            Pattern.compile("var\\s+main\\s*=\\s*[\"']([^\"']+\\.m3u8[^\"']*)[\"']", Pattern.CASE_INSENSITIVE),
            Pattern.compile("[\"']((?:https?://|/)[^\"'\\s]+\\.m3u8[^\"'\\s]*)[\"']", Pattern.CASE_INSENSITIVE)
    };

    public void resolvePlayableUrl(final String rawUrl, final ResolveUrlCallback callback) {
        if (TextUtils.isEmpty(rawUrl) || isDirectMediaStreamUrl(rawUrl)) {
            if (callback != null) {
                callback.onResolved(rawUrl);
            }
            return;
        }

        mNetExecutor.execute(new Runnable() {
            @Override
            public void run() {
                String extracted = null;
                HttpURLConnection conn = null;
                try {
                    URL pageUrl = new URL(rawUrl);
                    conn = openHttpConnection(pageUrl, 6000, 8000);
                    String contentType = conn.getContentType();
                    if (!isHtmlOrTextContentType(contentType)) {
                        // Immediate cancel for video/*, audio/*, application/octet-stream, etc.
                        conn.disconnect();
                        conn = null;
                    } else {
                        try (InputStream in = conn.getInputStream()) {
                            ByteArrayOutputStream bos = new ByteArrayOutputStream();
                            byte[] buf = new byte[4096];
                            int n;
                            while ((n = in.read(buf)) != -1) {
                                bos.write(buf, 0, n);
                                if (bos.size() >= MAX_SHARE_PAGE_BYTES) {
                                    break;
                                }
                            }
                            String html = new String(bos.toByteArray(), StandardCharsets.UTF_8)
                                    .replace("\\/", "/");
                            for (Pattern pat : M3U8_PATTERNS) {
                                Matcher m = pat.matcher(html);
                                if (m.find() && m.groupCount() >= 1) {
                                    String candidate = m.group(1);
                                    if (candidate.startsWith("http://") || candidate.startsWith("https://")) {
                                        extracted = candidate;
                                    } else if (candidate.startsWith("/")) {
                                        extracted = new URI(rawUrl).resolve(candidate).toString();
                                    }
                                    if (!TextUtils.isEmpty(extracted)) {
                                        break;
                                    }
                                }
                            }
                        }
                    }
                } catch (Exception ignored) {
                } finally {
                    if (conn != null) {
                        try {
                            conn.disconnect();
                        } catch (Exception ignored) {
                        }
                    }
                }

                final String finalUrl = !TextUtils.isEmpty(extracted) ? extracted : rawUrl;
                mMainHandler.post(new Runnable() {
                    @Override
                    public void run() {
                        if (callback != null) {
                            callback.onResolved(finalUrl);
                        }
                    }
                });
            }
        });
    }

    // ==================== Poster Image Cache & Loader ====================

    public void loadImage(final String urlString, final ImageView imageView) {
        if (imageView == null) {
            return;
        }
        imageView.setTag(urlString);
        imageView.setImageBitmap(null);
        if (TextUtils.isEmpty(urlString)) {
            return;
        }

        Bitmap cached = mImageCache.get(urlString);
        if (cached != null && !cached.isRecycled()) {
            imageView.setImageBitmap(cached);
            return;
        }

        mImageExecutor.execute(new Runnable() {
            @Override
            public void run() {
                Bitmap bmp = null;
                File diskFile = getDiskCacheFile(urlString);
                if (diskFile != null && diskFile.exists() && diskFile.length() > 0) {
                    bmp = BitmapFactory.decodeFile(diskFile.getAbsolutePath());
                }

                if (bmp == null) {
                    HttpURLConnection conn = null;
                    try {
                        conn = openHttpConnection(new URL(urlString), 10000, 15000);
                        if (conn.getResponseCode() < 400) {
                            byte[] bytes;
                            try (InputStream in = conn.getInputStream()) {
                                bytes = readAllBytes(in);
                            }
                            if (bytes.length > 0) {
                                BitmapFactory.Options opts = new BitmapFactory.Options();
                                opts.inJustDecodeBounds = true;
                                BitmapFactory.decodeByteArray(bytes, 0, bytes.length, opts);
                                opts.inSampleSize = calculateInSampleSize(opts, 360, 520);
                                opts.inJustDecodeBounds = false;
                                bmp = BitmapFactory.decodeByteArray(bytes, 0, bytes.length, opts);
                                if (bmp != null && diskFile != null) {
                                    try (FileOutputStream fos = new FileOutputStream(diskFile)) {
                                        fos.write(bytes);
                                    } catch (Exception ignored) {
                                    }
                                }
                            }
                        }
                    } catch (Exception ignored) {
                    } finally {
                        if (conn != null) {
                            conn.disconnect();
                        }
                    }
                }

                if (bmp != null) {
                    mImageCache.put(urlString, bmp);
                    final Bitmap finalBmp = bmp;
                    mMainHandler.post(new Runnable() {
                        @Override
                        public void run() {
                            Object tag = imageView.getTag();
                            if (urlString.equals(tag)) {
                                imageView.setImageBitmap(finalBmp);
                            }
                        }
                    });
                }
            }
        });
    }

    private File getDiskCacheFile(String urlString) {
        try {
            File dir = new File(mAppContext.getCacheDir(), "aura_posters");
            if (!dir.exists()) {
                dir.mkdirs();
            }
            String name = Integer.toHexString(urlString.hashCode()) + ".img";
            return new File(dir, name);
        } catch (Exception e) {
            return null;
        }
    }

    private static int calculateInSampleSize(BitmapFactory.Options options, int reqWidth, int reqHeight) {
        final int height = options.outHeight;
        final int width = options.outWidth;
        int inSampleSize = 1;
        if (height > reqHeight || width > reqWidth) {
            final int halfHeight = height / 2;
            final int halfWidth = width / 2;
            while ((halfHeight / inSampleSize) >= reqHeight && (halfWidth / inSampleSize) >= reqWidth) {
                inSampleSize *= 2;
            }
        }
        return Math.max(1, inSampleSize);
    }
}
