package com.debugly.fsplayerdemo.tv.source;

import android.content.Context;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.text.TextUtils;

import com.debugly.fsplayerdemo.tv.model.TVBoxModels.PlaylistItemMeta;

import java.io.BufferedReader;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.net.HttpURLConnection;
import java.net.URI;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

public final class M3UParser {

    public interface Callback {
        void onResult(List<PlaylistItemMeta> items, Exception error);
    }

    private static final Pattern ATTR_PATTERN =
            Pattern.compile("([a-zA-Z0-9_-]+)\\s*=\\s*\"([^\"]*)\"");

    private M3UParser() {
    }

    public static boolean isM3UUrl(String urlString) {
        if (TextUtils.isEmpty(urlString)) {
            return false;
        }
        String clean = urlString.trim();
        int qIdx = clean.indexOf('?');
        if (qIdx >= 0) {
            clean = clean.substring(0, qIdx);
        }
        int hIdx = clean.indexOf('#');
        if (hIdx >= 0) {
            clean = clean.substring(0, hIdx);
        }
        String lower = clean.toLowerCase(Locale.US);
        return lower.endsWith(".m3u") || lower.endsWith(".m3u8");
    }

    public static List<PlaylistItemMeta> parseM3UContent(String content, String baseUrl, boolean isLive) {
        List<PlaylistItemMeta> result = new ArrayList<>();
        if (TextUtils.isEmpty(content)) {
            return result;
        }
        if (content.startsWith("\uFEFF")) {
            content = content.substring(1);
        }

        String[] lines = content.split("\\r?\\n");
        String pendingTitle = null;
        String pendingLogo = "";
        String pendingGroup = "";
        boolean hasExtInf = false;

        for (String rawLine : lines) {
            String line = rawLine != null ? rawLine.trim() : "";
            if (line.isEmpty()) {
                continue;
            }
            if (line.startsWith("#EXTM3U")) {
                continue;
            }
            if (line.startsWith("#EXTINF:")) {
                hasExtInf = true;
                pendingTitle = "";
                pendingLogo = "";
                pendingGroup = "";

                String tvgName = "";
                Matcher m = ATTR_PATTERN.matcher(line);
                while (m.find()) {
                    String key = m.group(1).toLowerCase(Locale.US);
                    String val = m.group(2) != null ? m.group(2).trim() : "";
                    if ("tvg-name".equals(key)) {
                        tvgName = val;
                    } else if ("tvg-logo".equals(key)) {
                        pendingLogo = val;
                    } else if ("group-title".equals(key)) {
                        pendingGroup = val;
                    }
                }

                // Find comma outside quotes for display title
                int commaIdx = findCommaOutsideQuotes(line);
                if (commaIdx >= 0 && commaIdx + 1 < line.length()) {
                    pendingTitle = line.substring(commaIdx + 1).trim();
                }
                if (TextUtils.isEmpty(pendingTitle)) {
                    pendingTitle = tvgName;
                }
                continue;
            }
            if (line.startsWith("#EXTGRP:")) {
                String grp = line.substring("#EXTGRP:".length()).trim();
                if (!grp.isEmpty()) {
                    pendingGroup = grp;
                }
                continue;
            }
            if (line.startsWith("#")) {
                // Other comments or HLS tags (#EXT-X-...)
                continue;
            }

            // Stream URL line
            String resolvedUrl = resolveRelativeUrl(line, baseUrl);
            String title = pendingTitle;
            if (TextUtils.isEmpty(title)) {
                title = guessTitleFromUrl(resolvedUrl, result.size() + 1);
            }
            PlaylistItemMeta item = new PlaylistItemMeta(
                    resolvedUrl,
                    title,
                    pendingLogo,
                    pendingGroup,
                    isLive
            );
            result.add(item);

            pendingTitle = null;
            pendingLogo = "";
            if (!hasExtInf) {
                pendingGroup = "";
            }
        }

        return result;
    }

    private static int findCommaOutsideQuotes(String line) {
        boolean inQuotes = false;
        for (int i = 0; i < line.length(); i++) {
            char c = line.charAt(i);
            if (c == '"') {
                inQuotes = !inQuotes;
            } else if (c == ',' && !inQuotes) {
                return i;
            }
        }
        return line.lastIndexOf(',');
    }

    private static String guessTitleFromUrl(String url, int index) {
        try {
            Uri u = Uri.parse(url);
            String last = u.getLastPathSegment();
            if (!TextUtils.isEmpty(last)) {
                return last;
            }
        } catch (Exception ignored) {
        }
        return "频道 " + index;
    }

    private static String resolveRelativeUrl(String rawUrl, String baseUrl) {
        if (TextUtils.isEmpty(rawUrl) || TextUtils.isEmpty(baseUrl)) {
            return rawUrl;
        }
        String lower = rawUrl.toLowerCase(Locale.US);
        if (lower.startsWith("http://") || lower.startsWith("https://")
                || lower.startsWith("rtmp://") || lower.startsWith("rtsp://")
                || lower.startsWith("rtp://") || lower.startsWith("udp://")
                || lower.startsWith("mms://") || lower.startsWith("file://")
                || rawUrl.startsWith("/")) {
            return rawUrl;
        }
        try {
            if (baseUrl.startsWith("/")) {
                File parent = new File(baseUrl).getParentFile();
                if (parent != null) {
                    return new File(parent, rawUrl).getAbsolutePath();
                }
            } else {
                URI baseUri = new URI(baseUrl);
                return baseUri.resolve(rawUrl).toString();
            }
        } catch (Exception ignored) {
        }
        return rawUrl;
    }

    public static void parseM3UUrl(final Context context, final String urlString, final boolean isLive, final Callback callback) {
        final Handler mainHandler = new Handler(Looper.getMainLooper());
        new Thread(new Runnable() {
            @Override
            public void run() {
                try {
                    String trimmed = urlString != null ? urlString.trim() : "";
                    String content;
                    if (trimmed.startsWith("/") || trimmed.startsWith("file://")) {
                        String path = trimmed.startsWith("file://") ? Uri.parse(trimmed).getPath() : trimmed;
                        File file = new File(path != null ? path : trimmed);
                        try (InputStream in = new FileInputStream(file)) {
                            content = readStreamAsString(in);
                        }
                    } else if (trimmed.startsWith("content://") && context != null) {
                        try (InputStream in = context.getContentResolver().openInputStream(Uri.parse(trimmed))) {
                            content = readStreamAsString(in);
                        }
                    } else {
                        HttpURLConnection conn = TVBoxSourceManager.openHttpConnection(new URL(trimmed), 15000, 20000);
                        try {
                            int code = conn.getResponseCode();
                            if (code >= 400) {
                                throw new Exception("HTTP " + code);
                            }
                            try (InputStream in = conn.getInputStream()) {
                                content = readStreamAsString(in);
                            }
                        } finally {
                            conn.disconnect();
                        }
                    }

                    final List<PlaylistItemMeta> items = parseM3UContent(content, trimmed, isLive);
                    mainHandler.post(new Runnable() {
                        @Override
                        public void run() {
                            if (callback != null) {
                                if (!items.isEmpty()) {
                                    callback.onResult(items, null);
                                } else {
                                    callback.onResult(items, new Exception("M3U 播放列表为空或为单流地址"));
                                }
                            }
                        }
                    });
                } catch (final Exception e) {
                    mainHandler.post(new Runnable() {
                        @Override
                        public void run() {
                            if (callback != null) {
                                callback.onResult(new ArrayList<PlaylistItemMeta>(), e);
                            }
                        }
                    });
                }
            }
        }, "Aura-M3UParser").start();
    }

    private static String readStreamAsString(InputStream in) throws Exception {
        if (in == null) {
            return "";
        }
        ByteArrayOutputStream bos = new ByteArrayOutputStream();
        byte[] buf = new byte[8192];
        int n;
        while ((n = in.read(buf)) != -1) {
            bos.write(buf, 0, n);
        }
        return new String(bos.toByteArray(), StandardCharsets.UTF_8);
    }
}
