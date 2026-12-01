package com.debugly.aura.tv.server;

import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import android.text.TextUtils;
import android.util.Log;

import com.debugly.aura.tv.model.TVBoxModels.Site;
import com.debugly.aura.tv.model.TVBoxModels.SubscriptionEntry;
import com.debugly.aura.tv.model.TVBoxModels.TVBoxConfig;
import com.debugly.aura.tv.source.TVBoxSourceManager;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.BufferedInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.Inet4Address;
import java.net.InetAddress;
import java.net.InetSocketAddress;
import java.net.NetworkInterface;
import java.net.ServerSocket;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.util.Collections;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * Embedded LAN HTTP Server for Aura TV remote configuration via QR code scan.
 * Allows mobile phones / computers on the same LAN to:
 *  - Push remote JSON / M3U subscription URLs (Append or Overwrite)
 *  - Upload local .json / .m3u files from the phone directly to the TV
 *  - View, remove, or clear active aggregated sources on the TV
 *  - View, load, or delete history sources
 *  - Push a direct video / live stream URL to play immediately on the TV
 */
public class AuraConfigHttpServer {

    private static final String TAG = "AuraConfigHttpServer";
    private static final int DEFAULT_PORT = 8989;

    public interface ServerEventListener {
        void onRemoteLoadSource(String urlOrPath, boolean append);
        void onRemoteActiveSourcesChanged();
        void onRemotePlayDirectUrl(String url, String title, boolean isLive);
    }

    private static volatile AuraConfigHttpServer sInstance;

    private final Context mAppContext;
    private final Handler mMainHandler = new Handler(Looper.getMainLooper());
    private final ExecutorService mClientPool = Executors.newCachedThreadPool();

    private ServerSocket mServerSocket;
    private volatile boolean mRunning = false;
    private int mBoundPort = DEFAULT_PORT;
    private ServerEventListener mListener;

    public static AuraConfigHttpServer getInstance(Context context) {
        if (sInstance == null) {
            synchronized (AuraConfigHttpServer.class) {
                if (sInstance == null) {
                    sInstance = new AuraConfigHttpServer(context.getApplicationContext());
                }
            }
        }
        return sInstance;
    }

    private AuraConfigHttpServer(Context appContext) {
        mAppContext = appContext;
    }

    public void setListener(ServerEventListener listener) {
        mListener = listener;
    }

    public synchronized void startIfNeeded() {
        if (mRunning && mServerSocket != null && !mServerSocket.isClosed()) {
            return;
        }
        mRunning = true;
        new Thread(new Runnable() {
            @Override
            public void run() {
                for (int port = DEFAULT_PORT; port < DEFAULT_PORT + 15; port++) {
                    try {
                        ServerSocket ss = new ServerSocket();
                        ss.setReuseAddress(true);
                        ss.bind(new InetSocketAddress(port));
                        mServerSocket = ss;
                        mBoundPort = port;
                        Log.i(TAG, "AuraConfigHttpServer listening on port " + port);
                        break;
                    } catch (Exception ignored) {
                    }
                }
                if (mServerSocket == null) {
                    mRunning = false;
                    return;
                }
                while (mRunning && mServerSocket != null && !mServerSocket.isClosed()) {
                    try {
                        final Socket client = mServerSocket.accept();
                        mClientPool.execute(new Runnable() {
                            @Override
                            public void run() {
                                handleClient(client);
                            }
                        });
                    } catch (Exception e) {
                        if (mRunning) {
                            Log.w(TAG, "accept error: " + e.getMessage());
                        }
                    }
                }
            }
        }, "Aura-ConfigHttpServer").start();
    }

    public synchronized void stop() {
        mRunning = false;
        if (mServerSocket != null) {
            try {
                mServerSocket.close();
            } catch (Exception ignored) {
            }
            mServerSocket = null;
        }
    }

    public int getPort() {
        return mBoundPort;
    }

    public String getServerUrl() {
        String ip = getLocalIpv4Address();
        return "http://" + ip + ":" + mBoundPort;
    }

    public static String getLocalIpv4Address() {
        try {
            List<NetworkInterface> interfaces = Collections.list(NetworkInterface.getNetworkInterfaces());
            String fallback = null;
            for (NetworkInterface intf : interfaces) {
                if (!intf.isUp() || intf.isLoopback()) continue;
                String name = intf.getName() != null ? intf.getName().toLowerCase(Locale.US) : "";
                if (name.startsWith("dummy") || name.startsWith("tun") || name.startsWith("p2p")) continue;
                for (InetAddress addr : Collections.list(intf.getInetAddresses())) {
                    if (!addr.isLoopbackAddress() && addr instanceof Inet4Address) {
                        String ip = addr.getHostAddress();
                        if (name.startsWith("wlan") || name.startsWith("eth") || name.startsWith("en")) {
                            return ip;
                        }
                        if (fallback == null) {
                            fallback = ip;
                        }
                    }
                }
            }
            if (fallback != null) {
                return fallback;
            }
        } catch (Exception ignored) {
        }
        return "127.0.0.1";
    }

    private void handleClient(Socket socket) {
        try {
            socket.setSoTimeout(10000);
            InputStream rawIn = new BufferedInputStream(socket.getInputStream());
            OutputStream out = socket.getOutputStream();

            // Read HTTP headers
            ByteArrayOutputStream headerBos = new ByteArrayOutputStream();
            int prev3 = -1, prev2 = -1, prev1 = -1, curr;
            while ((curr = rawIn.read()) != -1) {
                headerBos.write(curr);
                if (prev3 == '\r' && prev2 == '\n' && prev1 == '\r' && curr == '\n') {
                    break;
                }
                prev3 = prev2;
                prev2 = prev1;
                prev1 = curr;
                if (headerBos.size() > 32768) {
                    break;
                }
            }

            String headerStr = new String(headerBos.toByteArray(), StandardCharsets.UTF_8);
            if (headerStr.isEmpty()) {
                socket.close();
                return;
            }

            String[] lines = headerStr.split("\\r?\\n");
            String[] reqParts = lines[0].split(" ");
            String method = reqParts.length > 0 ? reqParts[0].toUpperCase(Locale.US) : "GET";
            String path = reqParts.length > 1 ? reqParts[1] : "/";
            int qIdx = path.indexOf('?');
            if (qIdx >= 0) {
                path = path.substring(0, qIdx);
            }

            int contentLength = 0;
            for (int i = 1; i < lines.length; i++) {
                String line = lines[i];
                int colon = line.indexOf(':');
                if (colon > 0) {
                    String k = line.substring(0, colon).trim().toLowerCase(Locale.US);
                    String v = line.substring(colon + 1).trim();
                    if ("content-length".equals(k)) {
                        try {
                            contentLength = Integer.parseInt(v);
                        } catch (Exception ignored) {
                        }
                    }
                }
            }

            String bodyStr = "";
            if (contentLength > 0 && contentLength <= 8 * 1024 * 1024) {
                byte[] bodyBytes = new byte[contentLength];
                int readTotal = 0;
                while (readTotal < contentLength) {
                    int n = rawIn.read(bodyBytes, readTotal, contentLength - readTotal);
                    if (n <= 0) break;
                    readTotal += n;
                }
                bodyStr = new String(bodyBytes, 0, readTotal, StandardCharsets.UTF_8);
            }

            if ("OPTIONS".equals(method)) {
                sendResponse(out, 200, "text/plain; charset=utf-8", "OK");
            } else if ("GET".equals(method) && ("/".equals(path) || "/index.html".equals(path))) {
                sendResponse(out, 200, "text/html; charset=utf-8", buildWebPageHtml());
            } else if ("GET".equals(method) && "/api/state".equals(path)) {
                sendResponse(out, 200, "application/json; charset=utf-8", buildStateJson());
            } else if ("POST".equals(method) && "/api/load".equals(path)) {
                handleApiLoad(out, bodyStr);
            } else if ("POST".equals(method) && "/api/upload".equals(path)) {
                handleApiUpload(out, bodyStr);
            } else if ("POST".equals(method) && "/api/remove-active".equals(path)) {
                handleApiRemoveActive(out, bodyStr);
            } else if ("POST".equals(method) && "/api/clear-active".equals(path)) {
                handleApiClearActive(out);
            } else if ("POST".equals(method) && "/api/delete-history".equals(path)) {
                handleApiDeleteHistory(out, bodyStr);
            } else if ("POST".equals(method) && "/api/play".equals(path)) {
                handleApiPlay(out, bodyStr);
            } else {
                sendResponse(out, 404, "application/json; charset=utf-8", "{\"ok\":false,\"msg\":\"Not Found\"}");
            }
        } catch (Exception ignored) {
        } finally {
            try {
                socket.close();
            } catch (Exception ignored) {
            }
        }
    }

    private String buildStateJson() throws Exception {
        TVBoxSourceManager mgr = TVBoxSourceManager.getInstance(mAppContext);
        List<String> activeUrls = mgr.getActiveSubscriptionUrls();
        List<SubscriptionEntry> saved = mgr.getSavedSubscriptions();
        Site currentSite = mgr.getCurrentSite();
        TVBoxConfig cfg = mgr.getCurrentConfig();

        JSONObject root = new JSONObject();
        root.put("ok", true);
        root.put("serverUrl", getServerUrl());
        root.put("currentSite", currentSite != null ? currentSite.name : "");
        root.put("siteCount", cfg != null && cfg.sites != null ? cfg.sites.size() : 0);
        root.put("liveCount", cfg != null && cfg.lives != null ? cfg.lives.size() : 0);

        JSONArray activeArr = new JSONArray();
        for (String u : activeUrls) {
            activeArr.put(u);
        }
        root.put("activeUrls", activeArr);

        JSONArray savedArr = new JSONArray();
        for (SubscriptionEntry e : saved) {
            JSONObject o = new JSONObject();
            o.put("name", e.name);
            o.put("url", e.url);
            savedArr.put(o);
        }
        root.put("savedSubscriptions", savedArr);
        return root.toString();
    }

    private void handleApiLoad(OutputStream out, String bodyStr) throws Exception {
        JSONObject req = new JSONObject(bodyStr);
        final String url = req.optString("url", "").trim();
        final boolean append = req.optBoolean("append", true);
        if (url.isEmpty()) {
            sendResponse(out, 400, "application/json; charset=utf-8", "{\"ok\":false,\"msg\":\"地址不能为空\"}");
            return;
        }
        mMainHandler.post(new Runnable() {
            @Override
            public void run() {
                if (mListener != null) {
                    mListener.onRemoteLoadSource(url, append);
                }
            }
        });
        sendResponse(out, 200, "application/json; charset=utf-8", "{\"ok\":true,\"msg\":\"已推送到电视并开始加载\"}");
    }

    private void handleApiUpload(OutputStream out, String bodyStr) throws Exception {
        JSONObject req = new JSONObject(bodyStr);
        String filename = req.optString("filename", "source.json").trim();
        String content = req.optString("content", "");
        final boolean append = req.optBoolean("append", true);
        if (content.trim().isEmpty()) {
            sendResponse(out, 400, "application/json; charset=utf-8", "{\"ok\":false,\"msg\":\"文件内容为空\"}");
            return;
        }
        filename = filename.replaceAll("[^a-zA-Z0-9._\\-\u4e00-\u9fa5]", "_");
        if (filename.isEmpty()) {
            filename = "uploaded_source.json";
        }
        File dir = new File(mAppContext.getFilesDir(), "uploaded_sources");
        if (!dir.exists()) {
            dir.mkdirs();
        }
        final File target = new File(dir, filename);
        try (FileOutputStream fos = new FileOutputStream(target)) {
            fos.write(content.getBytes(StandardCharsets.UTF_8));
        }

        mMainHandler.post(new Runnable() {
            @Override
            public void run() {
                if (mListener != null) {
                    mListener.onRemoteLoadSource(target.getAbsolutePath(), append);
                }
            }
        });
        JSONObject resp = new JSONObject();
        resp.put("ok", true);
        resp.put("path", target.getAbsolutePath());
        resp.put("msg", "文件已上传至电视并开始加载：" + filename);
        sendResponse(out, 200, "application/json; charset=utf-8", resp.toString());
    }

    private void handleApiRemoveActive(OutputStream out, String bodyStr) throws Exception {
        JSONObject req = new JSONObject(bodyStr);
        final String url = req.optString("url", "").trim();
        if (!url.isEmpty()) {
            TVBoxSourceManager.getInstance(mAppContext).removeActiveSubscriptionUrl(url);
            mMainHandler.post(new Runnable() {
                @Override
                public void run() {
                    if (mListener != null) {
                        mListener.onRemoteActiveSourcesChanged();
                    }
                }
            });
        }
        sendResponse(out, 200, "application/json; charset=utf-8", "{\"ok\":true,\"msg\":\"已移除该启用源\"}");
    }

    private void handleApiClearActive(OutputStream out) throws Exception {
        TVBoxSourceManager.getInstance(mAppContext).clearActiveSubscriptions();
        mMainHandler.post(new Runnable() {
            @Override
            public void run() {
                if (mListener != null) {
                    mListener.onRemoteActiveSourcesChanged();
                }
            }
        });
        sendResponse(out, 200, "application/json; charset=utf-8", "{\"ok\":true,\"msg\":\"已清空全部启用源\"}");
    }

    private void handleApiDeleteHistory(OutputStream out, String bodyStr) throws Exception {
        JSONObject req = new JSONObject(bodyStr);
        String url = req.optString("url", "").trim();
        if (!url.isEmpty()) {
            TVBoxSourceManager.getInstance(mAppContext).removeSubscriptionWithUrl(url);
            mMainHandler.post(new Runnable() {
                @Override
                public void run() {
                    if (mListener != null) {
                        mListener.onRemoteActiveSourcesChanged();
                    }
                }
            });
        }
        sendResponse(out, 200, "application/json; charset=utf-8", "{\"ok\":true,\"msg\":\"已从历史记录删除\"}");
    }

    private void handleApiPlay(OutputStream out, String bodyStr) throws Exception {
        JSONObject req = new JSONObject(bodyStr);
        final String url = req.optString("url", "").trim();
        final String title = req.optString("title", "").trim();
        final boolean isLive = req.optBoolean("isLive", false);
        if (url.isEmpty()) {
            sendResponse(out, 400, "application/json; charset=utf-8", "{\"ok\":false,\"msg\":\"播放地址不能为空\"}");
            return;
        }
        mMainHandler.post(new Runnable() {
            @Override
            public void run() {
                if (mListener != null) {
                    mListener.onRemotePlayDirectUrl(url, !TextUtils.isEmpty(title) ? title : url, isLive);
                }
            }
        });
        sendResponse(out, 200, "application/json; charset=utf-8", "{\"ok\":true,\"msg\":\"已在电视上启动播放\"}");
    }

    private void sendResponse(OutputStream out, int statusCode, String contentType, String body) throws Exception {
        byte[] bytes = body != null ? body.getBytes(StandardCharsets.UTF_8) : new byte[0];
        String statusText = (statusCode == 200) ? "OK" : ((statusCode == 400) ? "Bad Request" : "Not Found");
        String headers = "HTTP/1.1 " + statusCode + " " + statusText + "\r\n"
                + "Content-Type: " + contentType + "\r\n"
                + "Content-Length: " + bytes.length + "\r\n"
                + "Access-Control-Allow-Origin: *\r\n"
                + "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
                + "Access-Control-Allow-Headers: Content-Type\r\n"
                + "Connection: close\r\n\r\n";
        out.write(headers.getBytes(StandardCharsets.UTF_8));
        out.write(bytes);
        out.flush();
    }

    private String buildWebPageHtml() {
        return "<!DOCTYPE html>\n"
                + "<html lang=\"zh-CN\">\n"
                + "<head>\n"
                + "<meta charset=\"utf-8\">\n"
                + "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1,maximum-scale=1,user-scalable=no\">\n"
                + "<title>Aura 影视库 · 电视端远程配置</title>\n"
                + "<style>\n"
                + ":root{--bg:#0f1218;--card:#181d27;--border:#2a3346;--accent:#0a84ff;--cyan:#2ac3de;--danger:#ff453a;--success:#34c759;--text:#f5f7fa;--sub:#9aa5b8;}\n"
                + "*{box-sizing:border-box;margin:0;padding:0;}\n"
                + "body{background:var(--bg);color:var(--text);font-family:-apple-system,BlinkMacSystemFont,'PingFang SC',sans-serif;padding:18px 14px 40px;max-width:680px;margin:0 auto;}\n"
                + ".header{display:flex;align-items:center;justify-content:space-between;margin-bottom:16px;}\n"
                + ".brand{display:flex;align-items:center;gap:10px;}\n"
                + ".dot{width:10px;height:22px;border-radius:5px;background:var(--accent);}\n"
                + "h1{font-size:19px;font-weight:700;}\n"
                + ".status-pill{font-size:12px;color:var(--cyan);background:rgba(42,195,222,0.12);border:1px solid rgba(42,195,222,0.3);padding:4px 10px;border-radius:99px;}\n"
                + ".card{background:var(--card);border:1px solid var(--border);border-radius:13px;padding:15px;margin-bottom:14px;}\n"
                + ".card-title{font-size:14px;font-weight:600;margin-bottom:10px;display:flex;justify-content:space-between;align-items:center;}\n"
                + "input[type=text],textarea{width:100%;background:#0c0e13;border:1px solid #313b50;color:var(--text);padding:11px 12px;border-radius:9px;font-size:14px;outline:none;}\n"
                + "input[type=text]:focus,textarea:focus{border-color:var(--accent);}\n"
                + ".row{display:flex;gap:8px;margin-top:10px;flex-wrap:wrap;align-items:center;}\n"
                + "button,.btn{background:#252c3c;color:var(--text);border:1px solid #364056;padding:9px 14px;border-radius:8px;font-size:13px;font-weight:600;cursor:pointer;}\n"
                + "button.primary{background:var(--accent);border-color:#3da0ff;color:#fff;}\n"
                + "button.danger{background:rgba(255,69,58,0.14);border-color:rgba(255,69,58,0.35);color:var(--danger);}\n"
                + ".seg{display:inline-flex;background:#10141c;border:1px solid var(--border);border-radius:8px;overflow:hidden;}\n"
                + ".seg button{border:none;border-radius:0;background:transparent;padding:8px 13px;color:var(--sub);}\n"
                + ".seg button.active{background:var(--accent);color:#fff;}\n"
                + ".item{display:flex;align-items:center;justify-content:space-between;gap:8px;padding:10px;background:#202634;border:1px solid #2d364a;border-radius:9px;margin-top:8px;}\n"
                + ".item-info{min-width:0;flex:1;}\n"
                + ".item-name{font-size:13.5px;font-weight:600;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;}\n"
                + ".item-url{font-size:11.5px;color:var(--sub);white-space:nowrap;overflow:hidden;text-overflow:ellipsis;margin-top:2px;}\n"
                + ".toast{position:fixed;bottom:18px;left:50%;transform:translateX(-50%);background:#0a84ff;color:#fff;padding:9px 18px;border-radius:99px;font-size:13px;font-weight:600;box-shadow:0 6px 20px rgba(0,0,0,0.45);display:none;z-index:99;}\n"
                + "</style>\n"
                + "</head>\n"
                + "<body>\n"
                + "<div class=\"header\">\n"
                + "  <div class=\"brand\"><div class=\"dot\"></div><h1>Aura 影视库 · 远程配置</h1></div>\n"
                + "  <div class=\"status-pill\" id=\"tvStatus\">已连接电视</div>\n"
                + "</div>\n"
                + "<div class=\"card\">\n"
                + "  <div class=\"card-title\"><span>1. 推送影视库 JSON / M3U 订阅源</span><button onclick=\"fillPreset()\">填入 IPTV 源</button></div>\n"
                + "  <input type=\"text\" id=\"sourceUrl\" placeholder=\"粘贴 https://.../tvbox.json 或 .m3u 链接\">\n"
                + "  <div class=\"row\" style=\"justify-content:space-between\">\n"
                + "    <div class=\"seg\">\n"
                + "      <button id=\"modeAppend\" class=\"active\" onclick=\"setMode(true)\">追加（汇集多源）</button>\n"
                + "      <button id=\"modeOver\" onclick=\"setMode(false)\">覆盖（替换现有）</button>\n"
                + "    </div>\n"
                + "    <button class=\"primary\" onclick=\"pushSource()\">推送并加载</button>\n"
                + "  </div>\n"
                + "  <div class=\"row\" style=\"margin-top:12px;padding-top:10px;border-top:1px solid #262f40\">\n"
                + "    <input type=\"file\" id=\"localFile\" accept=\".json,.m3u,.m3u8,.txt\" style=\"font-size:12.5px;color:var(--sub);flex:1\">\n"
                + "    <button onclick=\"uploadFile()\">上传本地文件到电视</button>\n"
                + "  </div>\n"
                + "</div>\n"
                + "<div class=\"card\">\n"
                + "  <div class=\"card-title\"><span>2. 推送视频直链到电视立即播放</span></div>\n"
                + "  <input type=\"text\" id=\"directUrl\" placeholder=\"粘贴 .m3u8 / .mp4 / rtsp / http://.../rtp/... 直播或点播地址\">\n"
                + "  <div class=\"row\" style=\"justify-content:space-between\">\n"
                + "    <label style=\"font-size:13px;color:var(--sub);display:flex;align-items:center;gap:6px\">\n"
                + "      <input type=\"checkbox\" id=\"directIsLive\"> 作为直播流播放（低延迟无预缓冲）\n"
                + "    </label>\n"
                + "    <button class=\"primary\" onclick=\"pushPlay()\">▶ 电视立即播放</button>\n"
                + "  </div>\n"
                + "</div>\n"
                + "<div class=\"card\">\n"
                + "  <div class=\"card-title\"><span id=\"activeTitle\">当前已启用源 (0)</span><button class=\"danger\" onclick=\"clearActive()\">全部清空</button></div>\n"
                + "  <div id=\"activeList\"></div>\n"
                + "</div>\n"
                + "<div class=\"card\">\n"
                + "  <div class=\"card-title\"><span id=\"histTitle\">历史订阅记录 (0)</span></div>\n"
                + "  <div id=\"histList\"></div>\n"
                + "</div>\n"
                + "<div class=\"toast\" id=\"toast\"></div>\n"
                + "<script>\n"
                + "let appendMode = true;\n"
                + "function setMode(a){appendMode=a;document.getElementById('modeAppend').className=a?'active':'';document.getElementById('modeOver').className=!a?'active':'';}\n"
                + "function showToast(m){const t=document.getElementById('toast');t.textContent=m;t.style.display='block';setTimeout(()=>t.style.display='none',2400);}\n"
                + "function fillPreset(){document.getElementById('sourceUrl').value='https://debugly.synology.me:8899/public/tv/IPTV-udpxy.m3u';showToast('已填入 IPTV 源');}\n"
                + "async function api(path,body){const r=await fetch(path,body?{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(body)}:undefined);return await r.json();}\n"
                + "async function refresh(){try{const s=await api('/api/state');document.getElementById('tvStatus').textContent=(s.currentSite?('当前站点: '+s.currentSite):'就绪')+' · '+s.siteCount+'站点 / '+s.liveCount+'直播';\n"
                + "const act=s.activeUrls||[];document.getElementById('activeTitle').textContent='当前已启用源 ('+act.length+')';\n"
                + "const al=document.getElementById('activeList');al.innerHTML=act.length?'':'<div style=\"color:#6c768a;font-size:13px;padding:8px 0\">暂未启用任何影视源</div>';\n"
                + "act.forEach(u=>{const d=document.createElement('div');d.className='item';d.innerHTML='<div class=\"item-info\"><div class=\"item-name\">'+u.split('/').pop()+'</div><div class=\"item-url\">'+u+'</div></div><button class=\"danger\" onclick=\"removeActive(\\''+u.replace(/'/g,'\\\\\\'')+'\\')\">移除</button>';al.appendChild(d);});\n"
                + "const hist=s.savedSubscriptions||[];document.getElementById('histTitle').textContent='历史订阅记录 ('+hist.length+')';\n"
                + "const hl=document.getElementById('histList');hl.innerHTML=hist.length?'':'<div style=\"color:#6c768a;font-size:13px;padding:8px 0\">暂无历史记录</div>';\n"
                + "hist.forEach(h=>{const d=document.createElement('div');d.className='item';d.innerHTML='<div class=\"item-info\"><div class=\"item-name\">'+(h.name||h.url)+'</div><div class=\"item-url\">'+h.url+'</div></div><div style=\"display:flex;gap:6px\"><button onclick=\"loadHist(\\''+h.url.replace(/'/g,'\\\\\\'')+'\\')\">加载</button><button class=\"danger\" onclick=\"delHist(\\''+h.url.replace(/'/g,'\\\\\\'')+'\\')\">✕</button></div>';hl.appendChild(d);});\n"
                + "}catch(e){}}\n"
                + "async function pushSource(){const u=document.getElementById('sourceUrl').value.trim();if(!u){showToast('请输入源地址');return;}const r=await api('/api/load',{url:u,append:appendMode});showToast(r.msg||'已发送');document.getElementById('sourceUrl').value='';setTimeout(refresh,1200);}\n"
                + "async function uploadFile(){const f=document.getElementById('localFile').files[0];if(!f){showToast('请先选择本地 .json 或 .m3u 文件');return;}const txt=await f.text();const r=await api('/api/upload',{filename:f.name,content:txt,append:appendMode});showToast(r.msg||'已上传');setTimeout(refresh,1000);}\n"
                + "async function removeActive(u){const r=await api('/api/remove-active',{url:u});showToast(r.msg);setTimeout(refresh,600);}\n"
                + "async function clearActive(){const r=await api('/api/clear-active',{});showToast(r.msg);setTimeout(refresh,600);}\n"
                + "async function loadHist(u){const r=await api('/api/load',{url:u,append:appendMode});showToast(r.msg);setTimeout(refresh,1000);}\n"
                + "async function delHist(u){const r=await api('/api/delete-history',{url:u});showToast(r.msg);setTimeout(refresh,400);}\n"
                + "async function pushPlay(){const u=document.getElementById('directUrl').value.trim();if(!u){showToast('请输入播放地址');return;}const live=document.getElementById('directIsLive').checked;const r=await api('/api/play',{url:u,title:u,isLive:live});showToast(r.msg);}\n"
                + "refresh();setInterval(refresh,3500);\n"
                + "</script>\n"
                + "</body>\n"
                + "</html>";
    }
}
