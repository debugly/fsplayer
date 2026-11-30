#!/usr/bin/env bash
# 生成这次发布的说明，写进 release-notes.md。内容包含 Apple 和 Android 两个部分。
#
# 用法: generate-release-notes.sh <env-file> <out-file>
#   env-file prepare-release-version.sh 产出的版本号文件
#   out-file 输出路径
#
# 一次发布包含全部平台，release 只有一份说明，所以这里一次写出两个部分
# （Apple 在前、Android 在后），不再各写一个文件再拼接。
set -euo pipefail

ENV_FILE="$1"
OUT="$2"

VERSION=$(grep -E "^VERSION=" "$ENV_FILE" | cut -d= -f2- | tr -d "'\"")
TAG=$(grep -E "^TAG=" "$ENV_FILE" | cut -d= -f2- | tr -d "'\"")
BASE_VERSION=$(grep -E "^BASE_VERSION=" "$ENV_FILE" | cut -d= -f2- | tr -d "'\"")
if [[ -z "$VERSION" || -z "$TAG" || -z "$BASE_VERSION" ]]; then
  echo "::error::$ENV_FILE 里缺少 VERSION / TAG / BASE_VERSION，先跑 prepare-release-version.sh" >&2
  exit 1
fi

# workflow 创建 Release 时用 --target 记录发布分支。快进合并后 dev 的 beta
# 也在 main 的第一父链上，单靠 Git 历史无法判断它是在哪个分支发布的。
release_branch=${GITHUB_REF_NAME:-$(git symbolic-ref --short HEAD)}
candidates=$(gh api --paginate --slurp 'repos/{owner}/{repo}/releases?per_page=100' |
  jq -r --arg branch "$release_branch" --arg current "$TAG" '
    [.[][] | select(.draft == false and .tag_name != $current)
     | select(.tag_name | test("^[0-9]+\\.[0-9]+\\.[0-9]+(-beta-[0-9]+)?$"))
     | select(.target_commitish == $branch or (.tag_name | contains("-beta-") | not))]
    | sort_by(.target_commitish == $branch, .published_at) | reverse | .[].tag_name')

# 先找该分支最近发布且已合入 HEAD 的版本。新分支首次发布时，从继承的正式版算起。
PREV_TAG=
while IFS= read -r candidate; do
  [[ -n "$candidate" ]] || continue
  if git show-ref --verify --quiet "refs/tags/$candidate" &&
     git merge-base --is-ancestor "refs/tags/$candidate" HEAD; then
    PREV_TAG=$candidate
    break
  fi
done <<< "$candidates"
if [[ -z "$PREV_TAG" ]]; then
  echo "::warning::当前分支没有历史发布 tag，Changelog 退回提交对比"
  PREV_TAG=$(git rev-parse --verify HEAD~1 2>/dev/null || git rev-parse HEAD)
  # 首次发布沿用 Changelog 的回退范围，只有根提交时也能给作者署名。
  CONTRIBUTOR_RANGE="${PREV_TAG}..HEAD"
  [[ "$PREV_TAG" != "$(git rev-parse HEAD)" ]] || CONTRIBUTOR_RANGE=HEAD
else
  CONTRIBUTOR_RANGE="refs/tags/${PREV_TAG}..HEAD"
fi

# 读 FFmpeg 实际是什么许可，写进 release 说明。
#
# 从 config.h 的 FFMPEG_LICENSE 读实际值，而不是写死LGPL-2.1——写死的话，
# configure 参数一旦变了（比如有人加了 --enable-gpl），说明会继续声称是 LGPL，
# 那才是真正的许可事故。CONFIG_GPL / CONFIG_NONFREE 被打开时也在说明里点出来，
# 不中断构建：FFToolChain 用什么参数编是上游的决定，发布流程只负责如实记录。
#
# 用法: ffmpeg_license <platform-dir>
ffmpeg_license() {
  local base="$1"
  local cfg
  # 每个 ABI 一份 config.h，内容一致，取第一份即可。
  cfg=$(find "$base" -path '*/include/libffmpeg/config.h' -type f | sort | head -1)
  if [[ -z "$cfg" ]]; then
    echo "::warning::${base} 下找不到 config.h，许可一栏按 LGPL-2.1-or-later 记录（未经核实）" >&2
    printf 'LGPL-2.1-or-later (unverified)'
    return 0
  fi

  local license
  license=$(sed -n 's/^#define FFMPEG_LICENSE \(.*\)$/\1/p' "$cfg" | head -1 | tr -d '"')
  if [[ -z "$license" ]]; then
    echo "::warning::${cfg} 里没有 FFMPEG_LICENSE，许可一栏按 LGPL-2.1-or-later 记录（未经核实）" >&2
    printf 'LGPL-2.1-or-later (unverified)'
    return 0
  fi

  # config.h 里写的是 "LGPL version 2.1 or later"，说明里用 SPDX 写法。
  local spdx
  case "$license" in
    *"LGPL"*) spdx="LGPL-2.1-or-later" ;;
    *)        spdx="$license" ;;
  esac

  # GPL / nonfree 会改变整个产物的许可，光写 LGPL 会误导下游，所以明确标出来。
  # 不中断构建：FFToolChain 用什么参数编是上游的决定，这里只负责如实记录。
  if grep -qE '^#define CONFIG_(GPL|NONFREE) 1' "$cfg"; then
    echo "::warning::$(basename "$(dirname "$(dirname "$(dirname "$cfg")")")") 里CONFIG_GPL/CONFIG_NONFREE 被打开了，产物不是纯 LGPL，发布说明里已注明" >&2
    printf '%s, plus --enable-gpl/--enable-nonfree' "$spdx"
    return 0
  fi

  printf '%s' "$spdx"
}

# 参照 FFToolChain 的 generate_dependency_notes，读取各平台的预编译发布 tag。
# 在子 shell 中加载配置，避免库配置里的 export 污染发布脚本的环境。
dependency_tag() {
  local name="$1" platform="$2"
  local cfg="FFToolChain/configs/libs/${name}.sh"
  local key="PRE_COMPILE_TAG_$(printf '%s' "$platform" | tr '[:lower:]' '[:upper:]')"
  if [[ ! -f "$cfg" ]]; then
    echo "::error::找不到 ${cfg}，无法读取 ${name} 的发布 tag" >&2
    return 1
  fi
  (
    # 上游配置允许通过未设置的环境变量选择镜像，不适用 nounset。
    set +u
    unset "$key"
    source "$cfg" || exit 1
    if [[ -z "${!key}" ]]; then
      echo "::error::${cfg} 未配置 ${key}，无法读取 ${name} 的发布 tag" >&2
      exit 1
    fi
    printf '%s' "${!key}"
  )
}

# 发布说明只列 ass 和 ffmpeg，链接文字使用该平台的预编译 tag。
# 用法: list_third_party <platform>
list_third_party() {
  local platform="$1" name tag
  local links=()
  for name in ass ffmpeg; do
    tag=$(dependency_tag "$name" "$platform") || return 1
    links+=("[${tag}](https://github.com/debugly/MRFFToolChainBuildShell/releases/tag/${tag})")
  done
  local IFS=、
  printf '%s' "${links[*]}"
}

# Apple 三个平台的 tag 都相同时合并，否则按平台分别列出。
list_third_party_apple() {
  local ios="" macos="" tvos=""

  local platform links
  for platform in ios macos tvos; do
    links=$(list_third_party "$platform") || return 1
    if [[ "$platform" == "ios" ]]; then ios="$links"
    elif [[ "$platform" == "macos" ]]; then macos="$links"
    else tvos="$links"; fi
  done

  if [[ "$ios" == "$macos" && "$macos" == "$tvos" ]]; then
    printf -- '- third-party: %s' "$ios"
  else
    printf -- '- iOS third-party: %s\n- macOS third-party: %s\n- tvOS third-party: %s' \
      "$ios" "$macos" "$tvos"
  fi
}

# Android AAR 那一段。写到 stdout，调用方追加进最终文件。
android_section() {
  # 坐标从 build.gradle 里读，不写死：groupId 和 artifactId 都在那里定义，改了之后
  # 这里会自动跟上。解析失败直接失败，不发空坐标的说明。
  local artifact_id group_id
  artifact_id=$(sed -n "s/.*coordinates(fsPublishGroupId, '\([^']*\)'.*/\1/p" \
    ijkmedia/wrapper/android/fsplayer/build.gradle | head -1)
  group_id=$(sed -n "s/.*findProperty('publishGroupId') ?: '\([^']*\)'.*/\1/p" \
    ijkmedia/wrapper/android/fsplayer/build.gradle | head -1)
  if [[ -z "$artifact_id" || -z "$group_id" ]]; then
    echo "::error::无法从 ijkmedia/wrapper/android/fsplayer/build.gradle 解析出 Maven 坐标" >&2
    return 1
  fi

  local third_party license
  third_party=$(list_third_party android) || return 1
  license=$(ffmpeg_license FFToolChain/build/product/android/universal)

  cat <<EOF
## Android AAR

- ABIs: ${ABIS}
- Changelog: [${PREV_TAG}...${TAG}](https://github.com/debugly/fsplayer/compare/${PREV_TAG}...${TAG})
- license: ${license}
- note: FFmpeg was linked into libfsplayer.so statically(namespace com.debugly.fsplayer)
- third-party: ${third_party}

### Gradle

\`\`\`
repositories { mavenCentral() }
dependencies { implementation '${group_id}:${artifact_id}:${VERSION}' }
\`\`\`

### Maven

\`\`\`xml
<dependency>
  <groupId>${group_id}</groupId>
  <artifactId>${artifact_id}</artifactId>
  <version>${VERSION}</version>
</dependency>
\`\`\`
EOF
}

# Apple xcframeworks 那一段。同样写到 stdout。
apple_section() {
  local third_party license
  third_party=$(list_third_party_apple) || return 1
  # 三个平台的 config.h 内容一致，取 iOS 那份即可。
  license=$(ffmpeg_license FFToolChain/build/product/ios/universal)

  cat <<EOF
## Apple xcframeworks

- platforms: iOS 12+, macOS 10.14+, tvOS 12+
- Changelog: [${PREV_TAG}...${TAG}](https://github.com/debugly/fsplayer/compare/${PREV_TAG}...${TAG})
- license: ${license}
- note: Objective-C framework, FFmpeg statically linked
${third_party}

### CocoaPods

\`\`\`ruby
pod "FSPlayer", :podspec => 'https://github.com/debugly/fsplayer/releases/download/${TAG}/FSPlayer.spec.json'
\`\`\`

### Swift Package Manager

#### Xcode 工程

1. 在 Xcode 中打开 App 工程，选择 **File → Add Package Dependencies…**。
2. 输入仓库地址：\`https://github.com/debugly/fsplayer-spm.git\`。
3. Dependency Rule 选择 **Exact Version**，填写 \`${VERSION}\`，点击 **Add Package**。
4. 选择 **FSPlayer** 产品，在 **Add to Target** 中选择使用它的 App target，完成添加。
5. 在 Swift 文件中通过 \`import FSPlayer\` 使用；Objective-C 文件使用 \`#import <FSPlayer/FSPlayer.h>\`。

#### Package.swift

在现有 Swift Package 的 \`Package.swift\` 中添加依赖，并关联到使用 FSPlayer 的 target（将 \`MyLibrary\` 替换为实际 target 名称）：

\`\`\`swift
// 合并到 Package(...) 的 dependencies 中
.package(
    url: "https://github.com/debugly/fsplayer-spm.git",
    exact: "${VERSION}"
)

// 合并到 Package(...) 的 targets 中
.target(
    name: "MyLibrary",
    dependencies: [
        .product(name: "FSPlayer", package: "fsplayer-spm")
    ]
)
\`\`\`

普通 App 的 .xcodeproj 不会自动读取 Package.swift。

### XcodeGen

将以下配置合并到现有 \`project.yml\`，将 \`MyApp\` 替换为实际 App target 名称，保留已有的 target 配置：

\`\`\`yaml
packages:
  FSPlayer:
    url: https://github.com/debugly/fsplayer-spm.git
    exactVersion: "${VERSION}"

targets:
  MyApp:
    dependencies:
      - package: FSPlayer
        product: FSPlayer
\`\`\`

生成工程并解析依赖（将工程名替换为实际名称）：

\`\`\`bash
xcodegen generate
xcodebuild -resolvePackageDependencies -project MyApp.xcodeproj
\`\`\`

集成后，Swift 代码通过 \`import FSPlayer\` 使用。SPM 仓库需先同步本次发布的 ${VERSION} 版本 tag。
EOF
}

# CHANGELOG 里当前版本号那一段，Apple 和 Android 共用，所以放在两个平台段落前面。
#
# 按 BASE_VERSION 匹配而不是 VERSION：beta 的 VERSION 是 1.1.1-beta-3，但 CHANGELOG
# 记的是 1.1.1（同一批改动在 beta 和正式版下是同一段），而且 beta 之间也不该各写
# 一段重复的 changelog。找不到对应小节就不输出任何内容——还没有为这个版本整理过
# changelog 时，说明里少一段比留个空标题好。
changelog_section() {
  local section
  # sed 打印的是闭区间：从 '## tag <base>' 行开始，到下一个 '## ' 标题行为止（含）。
  # 小节正文里不会有 '## ' 标题，所以这个边界是可靠的。
  section=$(sed -n "/^## tag ${BASE_VERSION}\$/,/^## /p" CHANGELOG.md)

  # sed 匹配不到时退出码是 0，所以不能靠退出码判断有没有这一段。
  if [[ -z "$section" ]]; then
    echo "::notice::CHANGELOG.md 里没有 tag ${BASE_VERSION} 的一段，跳过 changelog" >&2
    return 0
  fi

  # 去掉尾部那行下一个小节的标题（sed 范围包含它），否则会多出一个空标题。
  section=$(printf '%s\n' "$section" | sed '$d')

  # 去掉段首的 '## tag 1.1.1' 标题行：release 页面顶部已经有 'FSPlayer <tag>'
  # 大标题，再放一个版本号标题是重复的。正文直接跟在 '## What's Changed' 下。
  # 如果正文里还有 '## ' 小标题，降一级成 '### '，让整份说明只有一层二级标题
  # （What's Changed / Apple / Android）。
  #
  # '/./,$!d' 删掉开头的连续空行：CHANGELOG 里标题和第一条之间本来有空行，
  # 不去掉的话 '## What's Changed' 下面会连着两个空行。
  section=$(printf '%s\n' "$section" | tail -n +2 | sed -e 's/^## /### /' -e '/./,$!d')
  [[ -n "$section" ]] || return 0

  # 记录已输出，供组装时空出与下一段之间的空行。没有这一段时不能留行首空行。
  CHANGELOG_EMITTED=1
  printf '## What'"'"'s Changed\n\n%s\n' "$section"
}

# 按原作者和 Co-authored-by 署名，跳过合并提交、维护者的已知提交邮箱和机器人。
contributors_section() {
  local names
  names=$(git shortlog -se --no-merges --group=author --group=trailer:co-authored-by "$CONTRIBUTOR_RANGE" |
    awk '{
      if (!match($0, / <[^<>]+>$/)) next
      email = tolower(substr($0, RSTART + 2, RLENGTH - 3))
      name = substr($0, 1, RSTART - 1)
      sub(/^[[:space:]]*[0-9]+[[:space:]]+/, "", name)
      if (email ~ /^(qianlongxu@gmail\.com|qianlongxu@sohu-inc\.com|summerhanada@163\.com|debugly@icloud\.com)$/) next
      if (email ~ /^([0-9]+\+)?debugly@users\.noreply\.github\.com$/) next
      if (tolower(name) ~ /\[bot\]$/ || email ~ /\[bot\]@users\.noreply\.github\.com$/) next
      if (name == "" || tolower(name) == email) name = substr(email, 1, index(email, "@") - 1)
      if (name != "") print name
    }' | LC_ALL=C sort -fu)
  [[ -n "$names" ]] || return 0
  printf '## Contributors\n\n'
  printf '%s\n' "$names" | sed -e 's/[][\\`*_<>@&~]/\\&/g' -e 's/^/- /'
  echo
}

# 各个函数都直接输出而不是写文件，所以 set -e 能管到失败：任一环节出错
# （读不到三方库的 tag 或 Maven 坐标）都会停在这里，不会发出半份说明。
# 组装顺序：changelog、可选的贡献者名单，再接 Apple 和 Android。
{
  CHANGELOG_EMITTED=
  changelog_section
  [[ -z "$CHANGELOG_EMITTED" ]] || echo
  contributors_section
  apple_section
  echo
  android_section
} > "$OUT"

echo "generated $OUT"
