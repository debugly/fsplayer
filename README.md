[简体中文](README_zh-CN.md) · **English**

<div align="center">

<img src="./doc/banner.jpg" width="480" alt="FSPlayer">

## FSPlayer

[Apple Integration Guide](doc/getting-started-apple_en-US.md) · [Android Integration Guide](doc/getting-started-android_en-US.md) · [Changelog](CHANGELOG.md) · [Report an Issue](https://github.com/debugly/fsplayer/issues)

[![FSPlayer Version](https://img.shields.io/github/v/release/debugly/fsplayer?filter=%21Aura-%2A&sort=semver&color=green)](https://github.com/debugly/fsplayer/releases)
[![Maven Central](https://img.shields.io/maven-central/v/io.github.debugly/fsplayer)](https://central.sonatype.com/artifact/io.github.debugly/fsplayer)
![iOS 12.0](https://img.shields.io/badge/iOS-12.0-blue)
![macOS 10.15](https://img.shields.io/badge/macOS-10.15-blue)
![tvOS 12.0](https://img.shields.io/badge/tvOS-12.0-blue)
![Android 5.0](https://img.shields.io/badge/Android-5.0-blue)
![GitHub License](https://img.shields.io/github/license/debugly/fsplayer)

</div>

## Why FSPlayer

FSPlayer builds on [ijkplayer](https://github.com/bilibili/ijkplayer) with native ASS subtitle effects, 4K and HDR playback, and picture-in-picture. Hardware decoding is enabled by default on all supported platforms to reduce stutter and heat. The rendering backends support zero-copy texture uploads when hardware decoding is available.

FSPlayer is open source under the LGPL, actively maintained, and free to use.

## Features

| Feature | Support |
| --- | --- |
| FFmpeg | Based on FFmpeg 8.1.2 with hardware acceleration enabled and ongoing upgrades. |
| iOS | iOS 12 or later. The Xcode 27 configuration requires iOS 15 or later. |
| macOS | macOS 10.15 or later. The Xcode 27 configuration requires macOS 12 or later. |
| tvOS | tvOS 12 or later. The Xcode 27 configuration requires tvOS 15 or later. |
| Android | Android 5.0 (API 21) or later，supports 16 KB memory page sizes. |
| Rendering backends | Metal on Apple platforms. Android uses Vulkan when available and falls back to OpenGL ES 3. |
| Decoding and rendering | Supports 4K, HDR, AV1, and AVS3. Hardware decoding and HDR output depend on the platform and device. Supports switching between hardware and software decoding, video filters, deinterlacing with software decoding, and transparent video. |
| Subtitles and audio tracks | Supports embedded and external subtitles, including SRT, WebVTT, ASS, and bitmap formats such as PGS. Subtitle styling, subtitle delay, and audio delay are adjustable. |
| Local and network playback | Plays local files, live and on-demand HLS, and streams over HTTP(S), RTSP, RTMP, and SMB. Plays Blu-ray ISO images and BDMV folders over the network. |
| Playback controls | Supports accurate seeking, looping, variable playback speed, and multiple player instances. Reports download speed, buffering progress, and first-frame decode and render timings. |
| Video and output | Supports scaling, rotation, mirroring, brightness and contrast adjustments, frame capture, recording, and real-time PCM output. Some APIs vary by platform. |

[Full feature list](doc/all-feature_en-US.md)

## Try the Aura Video Library

The quickest way to try FSPlayer is to install Aura, a video library app that supports most of FSPlayer’s features on both macOS and Android.

- [Download the Android APK](https://github.com/debugly/Aura/releases?q=Aura+Android&expanded=true)
- [Download the macOS app](https://github.com/debugly/Aura/releases?q=Aura+macOS&expanded=true)
- [Install on macOS with Homebrew](https://github.com/debugly/homebrew-aura)

## Who Uses FSPlayer

FSPlayer is used as the playback engine in the following apps and libraries:

- [myBox](https://github.com/mytv-android/myBox) — TVBox-compatible media aggregation player for Android phones, tablets, and TVs; the FSPlayer core is downloaded on demand per ABI.
- [Verge](https://github.com/fennyshi-creator/verge-tv) — open-source Emby / Jellyfin client for Android TV.
- [TVPods](https://tvpods.wwdc.work/manual/zh) — live TV, VOD, radio, and podcast app for iPhone, iPad, and Mac, with FSPlayer as its advanced playback core.
- [DsPlayer](https://github.com/hjdhnx/dsplayer-plugin) — Android player that ships FSPlayer as its FS playback core plugin.
- [HSBTVBrowser](https://github.com/never88gone/HSBTVBrowser) — web browser for tvOS.
- [NasCabOS](https://github.com/nascab/NasCabOS) — NAS media center; its tvOS client plays video with FSPlayer.
- [merlin-player](https://github.com/fengxue12579/merlin-player) — Apple-platform player integrated via Swift Package Manager.
- [AndroidTV](https://github.com/yufanpin/AndroidTV) — Android TV player that migrated its playback core to FSPlayer.
- [lw_player](https://pub.dev/packages/lw_player) — Flutter video player plugin built on FSPlayer for Android, iOS, and macOS.
- [WYBasisKit](https://github.com/aiguanren/WYBasisKit-oc) — iOS utility toolkit that bundles FSPlayer.

Using FSPlayer in your app? Feel free to open a pull request to add it here.

## Quick Start

### Apple (Objective-C)

This example uses macOS.

```objc
#import <FSPlayer/FSPlayer.h>

FSOptions *options = [FSOptions optionsByDefault];
self.player = [[FSPlayer alloc] initWithContent:url options:options];

NSView<FSVideoRenderingProtocol> *playerView = self.player.view;
playerView.frame = self.playerContainer.bounds;
playerView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
[self.playerContainer addSubview:playerView];

self.player.shouldAutoplay = YES;
[self.player prepareToPlay];
```

### Android (Java)

Once the `SurfaceView` surface is ready, set the media source and prepare the player asynchronously.

```java
FSPlayer player = new FSPlayer();
player.setOption(FSPlayer.OPT_CATEGORY_PLAYER, "mediacodec", 1);
player.setDisplay(surfaceView.getHolder());
player.setDataSource(context, uri);
player.setOnPreparedListener(mp -> mp.start());
player.prepareAsync();
```

- [Full integration guide for iOS, macOS, and tvOS](doc/getting-started-apple_en-US.md)
- [Full integration guide for Android](doc/getting-started-android_en-US.md)

## License

FSPlayer is released under the [LGPL-2.1-or-later](COPYING.LGPLv2.1). Third-party components retain their respective licenses and copyright notices. [Distribution notices](NOTICE)

## Contributors

[![contrib.rocks](https://contrib.rocks/image?repo=debugly/fsplayer&max=1000)](https://contrib.rocks/image?repo=debugly/fsplayer&max=1000)

## FSPlayer-Pro

FSPlayer-Pro is available as a dynamic library. It adds Dolby Vision Profile 5, caching during HLS on-demand playback, seamless switching between audio tracks and quality levels, and faster first-frame startup and seeking for network ISO and BDMV playback. [Contact by email](mailto:debugly@icloud.com)
