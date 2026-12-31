## tag 1.2.0

- feat(player): reuse buffered packets on seek (#116)
- fix(hls): align seek ts_diff rounding with first_timestamp (#117)
- refactor(player): split ff_ffplay.c into modular compilation units (clock, filter, hwdec, audio, video, decoder, demux, api)
- bump macOS deployment target to 10.15
- feat(apple): support system HTTP proxy via CFNetwork
- upgrade dav1d to 1.6.0

## tag 1.1.5

- fix(Player): correct seek and A/V sync when audio and video stream timestamps are misaligned (#111)
- fix(Android): align Vulkan and OpenGL ES color output (#112)
- fix(Android): re-enable Maven Central AAR publishing in release workflow (#113)
- fix(Android): use real stream indices for track selection （#114）
- fix(Player): enable custom HLS demuxer （#115）

## tag 1.1.4

- fix(Apple): correct video range and HDR10 rendering （#5）
- fix(Apple): create picture-in-picture controller on demand (#107)
- fix(iOS): restore audio on return to the foreground when the app was backgrounded while loading a video （#13）
- fix(Android): add color space configuration so Vulkan can render HDR highlights when decoding with MediaCodec（PR #104）
- fix(Android): preserve full-range YUVJ420P frames during software playback to prevent washed-out video in OpenGL ES and Vulkan （#106）
- feature(Android): Enable MediaCodec AV1 decoder（PR #105）
- feature（Player）: Add external-clock-no-audio option so video-only streams can use the external clock instead of the video clock （#109）
- fix(Android): Handle Vulkan swapchain preTransform pre-rotation (#108)

## tag 1.1.3

- add Picture in Picture (PiP) support on iOS, macOS and Android #96
- add an OpenGL ES 3 fallback when Vulkan rendering cannot initialize or not support ahb on Android #101
- statically link libSMB2 on Android #101
- use libyuv for pixel format conversion on Android
- support Android 5.0（API 21）
- use openssl LTS version 3.5.9

## tag 1.1.2

- support Android 7.0（API 24）
- fix HEVC hardware decoding on android by enabling all mediacodec decoders instead of only h264
- rm deprecated rotatePreference property
- add FSVideoOutputProtocol new protocol
- replace setPauseInBackground with autoResumeOnForeground
- improve VideoToolbox foreground recovery on iOS and tvOS by replaying cached keyframe packets and filtering previously decoded frames, fix #68
- support transparent video and transparent background color, fix #56
- auto enable av1 videotoolbox hwaccel
- under the LGPL-2.1-or-later License #98
- upgrade openssl to 3.6.4 #95

## tag 1.1.1

- support setting the smb2 protocol timeout via the rw\_timeout option, fix #31
- fix HEIC tile-grid green tint
- refactor: vout output avframe instead of CVPixelBuffer,SDL\_VoutOverlay aggregates the AVFrames of the tile grid pieces

## tag 1.1.0

- Update OpenSSL and other libraries #95
- fix ffmpeg8 can't find libwep decoder bug

## tag 1.0.9

- fix some intel device display green screen or snow pixel screen bug
- optimize subtitle logic
- FSPlayer support sync destroy

## tag 1.0.8

- fix intel flash new picture bug when use 2x speed play
- enable video filter chain and support software deinterlacing
- fix hdr directly output bug, #93
- fix High probability of lagging and black screen during rotation on iOS #87

## tag 1.0.7

- upgrade FFmpeg to 8.1.2
- support Gaussian Blur
- tile grid HEIC support rotate
- fix intel crash, use uyvy format and enable metal texture cache
- support display hdr directly, fix #30
- improve drop audio pcm data logic, fix #35
- when audio stream is over, use video clock position as current position
- toggle videotoolbox\_hwaccel decoder no need stop player
- rm methods: checkIfFFmpegVersionMatch and checkIfPlayerVersionMatch

## tag 1.0.6

- dropped support for older OS versions, required minimum of macOS 10.14 and iOS 12
- cleanup legacy OpenGL logic
- fix subtitle missing issue #33
- fix ass force set marginV style fault
- fix playback rate 1.0 drop audio bug
- support tile grid HEIC
- improve the iso judgment

## tag 1.0.5

- upgrade FFmpeg to 7.1.3
- enable crypto protocol, support aes128 encrypted hls
- fix Metal display garbage color on Intel Iris Graphics
- deprecate checkIfFFmpegVersionMatch
- fix FSSDLAudioQueueController crash
- clean ijklas
- use cvdisplaylink drive metalview refresh frame
- fix subtitle crash
- add videoRenderingWillDisplay method,you can handle the video frame before display

## tag 1.0.4

- rename ijk\_ass\_\* to fs\_ass\_\*
- user agent use **fsplayer** instead of ijkplayer by default
- update dar、scaling、rotate、color preference refresh picture automatically
- fix some mp4 can't smoothly play bug #64
- FSPlayer support async relese  by default #70
- improve rotate animation experience #76
- deprecate initWithContentURL and initWithMoreContent API #78

## tag 1.0.3

- support give up setup AudioSession on iOS platform #60
- support async destroy player when set player to nil even though not call shutdown
- improve playveiw animation
- add g726le and g726be decoders
- fix videotoolbox can't decode some h264 video bug
- rename subtitle option to subtitle\_mix
- support custom audio rendering
- support get video-master diff
- add libwebp decoder
- add webp demuxer for animated webp images
- fix removeFromSuperview triggered reshape crash when use OpenGL backend
- fix the display of PNG images with transparency channels

## tag 1.0.2

- upgrade FFmpeg to 7.1.1
- upgrade openssl to 3.5.0
- add dvdnav dependency
- fix some hls/ts can’t use videotoolbox accel bug
- fix shutdown crash when use OpenGL backend
- fix snapshot not keep video rational bug when use metal backend

## tag 1.0.1

- fix dash file error "unterminated entity reference" #7
- example abandon CocoaPods
- support choose audio channel(left,right,stereo)
- support fast record video
- fix metal maybe display pink frame bug

## tag 1.0.0

- use FFmpeg n6.1.1
- the bdmv detection time is saved and detection in read\_thread
- fix opengl display first PIX\_FMT\_PAL8 subtitle bug
- fix ijkio eof bug
- max-buffer-size increate to 500MB
- fix ass subtitle bottom margin bug

