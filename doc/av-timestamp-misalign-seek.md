# 音视频开始/结束时间戳不对齐导致的 seek 异常 — 分析与修复方案

## 背景与测试素材

四个测试文件（时长均 20s，容器 `start_time=0`）：

| 文件 | video | audio | 说明 |
|---|---|---|---|
| `audio-start-early.mp4` | 10–20s | 0–20s | 音频比视频早开始 10s |
| `audio-start-late.mp4` | 0–20s | 10–20s | 音频比视频晚开始 10s |
| `audio-end-early.mp4` | 0–20s | 0–10s | 音频比视频早结束 10s |
| `audio-end-late.mp4` | 0–10s | 0–20s | 音频比视频晚结束 10s |

用户观察到的现象：

- **audio-end-late**：0–9s seek 正常；9–20s seek 必定从 ~9s 起播，视频放几帧后停住、声音继续。
- **audio-end-early**：0–9s seek 正常；10–20s seek 时进度条从 10s 走、画面从目标位置走，画面放完进度条还没到头。
- **audio-start-early**：从头播放画面缓慢推进、av diff 收敛、音视频一起结束；0–9s seek 进度条从 10s 起。
- **audio-start-late**：从 10s 起播、画面加倍更新、av diff 收敛，音频先结束后视频拖到约 25s 才结束；0–10s seek 进度条从 10s 起。

## 根因

整条时间轴是容器呈现时间轴。本例 `ic->start_time=0`，`ffp_get_current_position_l` / `ffp_seek_to_l` 中基于 `ic->start_time` 的偏移补正为 0，因此问题不在容器级偏移，而在于：

> **播放器把音频当作唯一主时钟（`AV_SYNC_AUDIO_MASTER`），位置与同步全程取音频原始 PTS。一旦某段时间轴上音频「不存在」（开头空档或结尾提前结束），音频时钟就不再代表真实呈现位置。** 同时**精准 seek 为双线程设计**：音、视两路各自向 `seek_pos` 丢帧并互相 `CondWait` 等待对方到位；当目标区间缺失某一轨时，该路永远到不了目标，耗满 `accurate_seek_timeout` 后两路各自就地收场、彼此错位。

关键代码位置（`ijkmedia/ijkplayer/ff_ffplay.c`）：

- `ffp_get_current_position_l` (`:5677`)：位置只认 `get_master_clock`（音频），仅当其为 NaN 时才回退 `vidclk`。
- `ffp_seek_to_l` (`:5643`) / read 线程 seek 段 (`:4523`)。
- `get_master_clock` / `get_master_sync_type` / `update_master_sync_type` (`:921` / `:139` / `:144`)：主时钟类型只按「有无音频」静态决定，不随当前区间变化。
- 精准 seek 双线程：视频侧 `queue_picture` (`:1671`)、音频侧 `audio_decode_frame` (`:2352`)，互等 `video_accurate_seek_cond` / `audio_accurate_seek_cond`。

## Stage 0 实测确认（doc/FSAVSYNC*.log，精准 seek 关闭）

> 注：所有 `FSAVSYNC` 调试日志插桩已在验证通过后移除；`ff_ffplay.c` 仅保留正式修复与一条 `seek by audio stream` 信息日志。doc 下的 `FSAVSYNC*.log` 为采集到的原始 trace，留档备查。

trace 推翻了「精准 seek 死等」的初步假设（本次 `enable-accurate-seek` 关闭，全程 0 条 accurate 日志），确认是两个独立根因：

### 根因 A — demux seek 按视频流定位，目标落在视频覆盖范围外时被钳位并拖走音频
`avformat_seek_file(ic, -1, …)` 用默认流（视频）定位。目标超出视频 `[start, start+dur]` 时，demuxer 钳到视频最近关键帧，另一条轨被一起拖走：

- **end-late**（V:0–10, A:0–20）seek 16.5：log `seek req … target=16.522 … viddec.fin=1/1` → 落点 `pos=8978 audclk=8.978 vidclk=9.072`。音视频都从 ~9 播，视频几帧后 EOF、音频续播。
- **start-early**（V:10–20, A:0–20）seek 3.465：log `seek req … target=3.465` → 落点 `pos=9917 audclk=9.917 vidclk=10.056`。都从 ~10 播。

### 根因 B — 位置/主时钟恒取音频时钟，音频不覆盖当前区间时它不代表真实进度
`get_clock` 对音频时钟在「已结束」后以墙钟速率**空跑**，在「迟开始」时一出首帧即跳到首 pts；两种情况 audclk 都不是 NaN，所以 `ffp_get_current_position_l` 的 NaN→vidclk 回退从不触发：

- **end-early**（V:0–20, A:0–10）seek 14.4：log 落点 `pos=9871 audclk=9.872(fin=1) vidclk=14.119`，audclk 空跑→进度从 ~10 爬、画面从 14 爬，画面(19.9)放完进度(15.6)没到头。
- **start-late**（V:0–20, A:10–20）从 0 播：log `first audio frame pts=10.000` 紧接 `pos=9885 audclk=9.885 vidclk=0.154`——进度一出音频首帧即跳 10；随后视频被从属时钟硬追（`vidclk` ~1.6x 加速，av diff 收敛）。
- seek 到两条轨都覆盖的区间（end-early 0–9、start-late/early 10–20）全部正常，印证「覆盖」是关键。

## 修复设计（逐阶段实现与验证）

**原则**：保留完整时间轴 0–duration；seek 按能覆盖目标的流定位；任一区间内让位置/同步跟随当前仍存在的那条轨。

### Fix A — seek 选流（根因 A；对正常文件零影响）✅ 已实现并验证
read 线程 seek 段：若视频流不覆盖 `seek_target` 而音频流覆盖，则改用音频流索引定位（min/target/max 从 `AV_TIME_BASE` rescale 到音频 `time_base`）；否则维持默认 `-1`（视频总覆盖目标的正常文件行为不变）。byte seek 不走此逻辑。新增 `ffp_stream_covers_ts()`。
验证（doc/FSAVSYNC2.log）：end-late seek→15.4 落点 `audclk=15.422` 从目标续播到 20；start-early seek→2.73 落点 audclk 从 2.7 推进。落点与进度条均正确。

### Fix B2 — 音频独占区间的视频行为（根因 B 同步部分，seek 场景；中风险）✅ 已实现
Fix A 把音频正确落到「音频独占区间」后，暴露视频两种异常（FSAVSYNC2.log 实锤）：end-late seek→15（视频已结束）残帧 9→10 被重放；start-early seek→2.7（视频内容在 10+）画面从 10 半速爬行。
`video_refresh` 中新增仅在大间隙(>1s)+audio-master+非 step/seek+master 有效时介入的分支：
- 视频远落后 master 且**视频流不覆盖 master 位置**(`!ffp_stream_covers_ts(video, master)`，即 master 已越过视频末尾) → 快速丢残帧到末帧冻结；
- 视频远领先 master 且**音频仍在供给**(`auddec.finished!=audioq.serial`) → 冻结当前帧等音频追上。
用「视频是否覆盖 master」区分：end-late seek(master 越过视频末尾)的尾部残帧会被 DROP（即使视频尚未 finished，也不会逐帧重放）；start-late 从头播放(master=10 落在视频 0–20 内)不触发 DROP；end-early seek(音频已结束)不触发 HOLD。正常亚秒同步不受影响。

### Fix B1 — 位置回退到有效轨（根因 B 的进度部分；低风险）✅ 已实现
`ffp_get_current_position_l`：音视频皆存在且 master 有效时，若「音频已结束(`auddec.finished==audioq.serial`)」或「音频不覆盖当前画面位置(`!ffp_stream_covers_ts(audio, vidclk)`)」，进度改用 `vidclk`；否则维持 audclk。用「音频是否覆盖 vidclk」区分 start-late(不覆盖→vidclk)与 end-late(覆盖→保持 audclk)。正常对齐文件音频覆盖且未结束→零回归。
预期：end-early/start-late seek 到「视频覆盖但音频不覆盖」区间后，进度条起点与画面一致；end-early 从头播放 10–20 段进度随画面走到 20。

### Fix B3 — start-late 从头播放的主时钟与音频门控（根因 B 最难子项；较高风险）✅ 已实现
start-late（视频 0–20、音频 10–20）从 0 播放：音频采样(pts 10+)在呈现时间 0 就被输出 → 全程有声 + 视频被跳变的 audclk 当从属时钟硬追而加速。
实现：`sdl_audio_callback` 开头门控——当 vidclk 尚未到达音频起始(`!ffp_stream_covers_ts(audio, vidclk)`)且音频内容在未来(audclk 为 NaN 或 > vidclk)时，输出静音并直接返回，不消费 audio_buf、不更新 audclk(保持 NaN)。连锁效果：master 为 NaN → 进度跟随 vidclk(B1)、`compute_target_delay` 的 diff 为 NaN → 视频自然 1x；到 vidclk 推进到音频起始，门控打开，音频从起始出声、audclk 接管并与 vidclk 平滑交接。
配套：`video_refresh` 的「seek 后等待音频时钟」块加守卫——仅当音频应覆盖当前画面位置却 master 仍 NaN 才等待，避免门控期间(audclk 正常为 NaN)挂起视频。
补丁：门控的呈现位置参考优先用 vidclk；seek 刚完成、首帧视频未解出时 vidclk 仍为 NaN，改用 extclk(seek 时已置为目标位置)。另：门控条件不得排除 `step_on_seeking`——seek→首帧这段窗口正是最需静音处，曾因误带 `!step_on_seeking` 导致每次 seek 到无音频区都漏音，已移除。
门限排除：end-early(音频已结束，`auddec.finished==audioq.serial`)、end-late/正常对齐(音频覆盖全程)均不触发。
预期：start-late 从 0 播放时 0–10 静音、视频自然速率播放，到 10s 音频加入并同步；进度从 0 走。

## 风险与回归面

核心同步/seek 是全量媒体公共路径，Fix B2 需重点回归：正常对齐文件、纯音频、纯视频、带封面音频(attached_pic)、直播(realtime/external_clock)、循环播放、变速。三端（iOS/Android/Harmony）共用此 C 层，改完都要过。

## 验证矩阵

每个文件：从头播放观察起点/速度/结束时刻；在 0–9s 与缺失区间各 seek 若干次，核对**进度条起点 == 画面内容 == seek 目标**，且音视频在覆盖区同步、结束时刻符合预期。Stage 0 的日志保留至验证通过再摘。

| 文件 | 从头播放预期 | seek 缺失区间预期 |
|---|---|---|
| start-early | 进度从 0 起，视频 10s 出现，音画 10–20 同步 | 进度/画面/目标一致 |
| start-late | 进度从 0 起，视频 0–10 正常速、无加倍快进，音频 10s 加入 | 进度/画面/目标一致 |
| end-early | 音画 0–10 同步，10–20 仅视频，进度随画面走到 20 | 进度/画面/目标一致 |
| end-late | 音画 0–10 同步，10–20 仅音频，进度随音频走到 20 | 进度/画面/目标一致 |
