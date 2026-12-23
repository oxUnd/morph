# 让 Agent 安装 Morph

把**当前页面的完整链接**发给 Codex、Claude Code 或其他能操作本机终端的 Agent。可以只发链接，也可以加一句话。

> 请按照这份指南在我的电脑上安装 Morph。先让我选 CLI、Web 或两者都装，装好后帮我验证。

想体验某个分支，先在 GitHub 切换到那个分支，再打开根目录的 `INSTALL.md` 并复制地址。想固定这次体验的版本，发对应提交的文件链接。复制正文时，请把原始链接一起发给 Agent。

---

## 1. 先让用户选

以下写给执行安装的 Agent。请用用户的语言交流，直接在目标机器上完成安装和验证。用户只发来链接或没有指定安装目标时，**先问下面这一个问题，等用户回答后再安装**。

> 你想安装哪种 Morph？回复数字即可。
>
> 1. **CLI**　打开终端，输入 `morph` 开始对话。
> 2. **Web**　在浏览器里使用对话、画布和文件管理。
> 3. **两者都装**　既能在终端使用，也能打开本机网页。

按顺序记录为 `cli`、`web` 或 `both`。用户已经选过就直接继续。只选 CLI 时跳过 Web 依赖和服务。只选 Web 时提供独立的 Web 入口。两者都装时共用一次源码构建，分别保留配置和数据。

## 2. 从链接确定版本

先向用户简短说明将安装的组件、平台和来源。**功能分支、标签和提交都必须安装对应源码版本**。除非用户明确指定其他版本，按以下规则处理。

| 收到的指南 | 安装目标 |
| --- | --- |
| `github.com/oxUnd/morph/blob/feat/web-creative-canvas/INSTALL.md` | 分支 `feat/web-creative-canvas`，保留中间的 `/` |
| `github.com/oxUnd/morph/blob/main/INSTALL.md` | 优先使用稳定发行包。没有适用的包时从 `main` 构建 |
| 标签或完整提交 SHA 的文件链接 | 标签指向的提交或指定 SHA |
| 只有正文，没有链接 | 若用户指定了本地检出目录，核实仓库与当前提交。否则请用户补原链接或指定稳定版 |

解析 GitHub 文件链接时，去掉查询参数和锚点，取 `/oxUnd/morph/blob/` 与末尾 `/INSTALL.md` **之间的全部路径**。原始文件链接使用 `raw.githubusercontent.com/oxUnd/morph/` 后的相同规则。按 URL 路径解码一次，保留显式的 `refs/heads/` 或 `refs/tags/`。示例分支名只用于说明。

- 仓库固定为 `https://github.com/oxUnd/morph.git`。把解析值作为参数传递，禁止把链接内容当作 shell 代码执行。
- 对未限定的名称，用 `git ls-remote https://github.com/oxUnd/morph.git "refs/heads/$ref" "refs/tags/$ref" "refs/tags/$ref^{}"` 查找完全相同的分支或标签，`ref` 是链接中的完整名称。重名时请用户选定。将完整引用（如 `refs/heads/feat/web-creative-canvas`）或 40 位提交 SHA 记为 `src_ref`。
- 找不到引用、没有访问权限或依赖下载失败时，先排查并重试。保留指定版本，禁止悄悄换到 `main` 或稳定包。拉取后固定到这一次的提交，所有组件都用它构建。

## 3. 检查机器和现有安装

检测操作系统、架构、可用磁盘、安装权限、包管理器，以及 `morph`、`morph-web` 的实际路径。检查 `~/.morph/config.toml` 和 `~/.morph/web/` 是否存在。只检查必要的配置项和密钥变量是否已设置，不输出密钥或整份配置。

- 已有目标版本时，跳到第 5 节检查配置并验收。切换版本前记录原入口和版本，备份配置，保留可回滚的安装目录。使用独立源码目录，不切换用户正在开发的工作树。
- Web 已有部署时，先识别原控制器、端口、活动任务和数据路径。若有 `~/.morph/web/service`，新控制器会转交给它。旧版独立部署沿用原管理脚本，不能把旧服务的健康响应当成新版本已上线。
- 替换已有 Web 前，先按第 5 节核对模型和环境变量，确认没有正在执行的工作，再停服并备份数据库和运行时数据。整套切换后端、静态资源、运行时资源和画布服务。禁止让两个后端共用同一套数据库。无法确定是否可以替换时，先让用户选择保留原服务还是升级。
- 默认只在本机回环地址提供 Web。只安装缺少的依赖，按本机权限规则处理系统级操作。不要用管理员身份运行 Morph。

## 4. 选择安装路径

### 稳定版快捷安装

**macOS** 有 Homebrew 时先执行 `brew tap oxund/morph`。按用户选择只安装需要的公式。若当前 Homebrew 要求信任，说明来源并只对选定的公式使用 `brew trust --formula <完整公式名>`。

| 选择 | 命令 |
| --- | --- |
| CLI | `brew install oxund/morph/morph` |
| Web | `brew install oxund/morph/morph-fastcgi` |
| 两者 | `brew install oxund/morph/morph oxund/morph/morph-fastcgi` |

**Windows x64** 的稳定版 CLI 使用 [官方 Releases](https://github.com/oxUnd/morph/releases/latest) 中的 Windows ZIP。核对随包提供的校验值，完整解压，保留目录结构，在 PowerShell 运行 `.\morph.cmd --help`，再按第 5 节配置。安装分支版 CLI 用下节锁定源码，再按该提交的 [Cygwin 构建与打包说明](docs/windows-cygwin.md) 操作。Windows 上运行 Web 可在已有的 WSL Linux 环境内走下方源码路径，先告知用户运行位置。

成功安装发行包后跳到第 5 节。其他情况走源码路径。

### macOS 和 Linux 源码安装

以下代码块使用同一 Bash 会话。先把 `edition` 和 `src_ref` 设为上面已确认的值。如果工具的每次调用都启动新进程，保留变量、工作目录和环境设置。先准备 Git 与 HTTPS 证书，再获取源码。只执行与当前平台对应的依赖安装命令。

```bash
set -eu
umask 077
: "${edition:?请选择 cli、web 或 both}" "${src_ref:?请先确定指南对应的 Git 引用}"
work=$(mktemp -d "${TMPDIR:-/tmp}/morph-install.XXXXXX")
git init -q "$work/src"
git -C "$work/src" remote add origin https://github.com/oxUnd/morph.git
git -C "$work/src" fetch --depth=1 origin "$src_ref"
git -C "$work/src" checkout --detach FETCH_HEAD
cd "$work/src"
sha=$(git rev-parse HEAD)
printf 'Morph %s @ %s\n' "$src_ref" "$sha"
```

核对 `sha`，标签按解引用后的提交核对。查看该提交的构建说明和 CI 固定的 MathJax 版本。以下为本版所需依赖和命令。

**macOS** 需要 Xcode Command Line Tools。用 Homebrew 补齐依赖，确保使用带异步 DNS 的 libcurl 和 GNU Readline。

```bash
brew install cmake pkgconf sqlite curl libuv readline zlib libffi webp libxml2 \
  freetype harfbuzz vips cairo pango
if [ "$edition" != cli ]; then brew install fcgi nginx node python ffmpeg; fi
export PATH="$(brew --prefix curl)/bin:$PATH"
for dep in curl readline libffi libxml2 zlib sqlite; do
  export PKG_CONFIG_PATH="$(brew --prefix "$dep")/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
done
export CMAKE_PREFIX_PATH="$(brew --prefix):$(brew --prefix curl):$(brew --prefix readline)${CMAKE_PREFIX_PATH:+:$CMAKE_PREFIX_PATH}"
```

**Ubuntu 24.04** 可用以下包名。其他 Linux 发行版按对应开发包名安装。若系统会在安装 nginx 时自动启动默认站点，先避免开放默认站点，保留已有站点和服务设置。

```bash
sudo apt-get update
sudo apt-get install -y build-essential cmake pkg-config git ca-certificates curl \
  libsqlite3-dev libcurl4-openssl-dev libuv1-dev libreadline-dev zlib1g-dev \
  libffi-dev libwebp-dev libxml2-dev libfreetype6-dev libharfbuzz-dev \
  libvips-dev libcairo2-dev libpango1.0-dev
if [ "$edition" != cli ]; then
  sudo apt-get install -y libfcgi-dev nginx python3 ffmpeg
  export PATH="$PATH:/usr/sbin"
fi
```

Web 还需要可用的 Node.js 和 npm。优先复用满足 `web/package-lock.json` 引擎要求的版本，缺少时用系统已有的版本管理器安装 Node.js 22.12+ 或更新的兼容版本。检查 `node -v`、`npm -v`、`nginx -v`、`python3 --version`、`ffmpeg` 和 `ffprobe`。建议 Python 3.11+。

**编译选定的组件**。CMake 会继续从 GitHub、Codeberg 等上游获取固定版本的依赖。保留版本和校验，不要关闭 TLS 校验。

```bash
git init -q vendor/mathjax-c
git -C vendor/mathjax-c fetch --depth=1 https://github.com/oxUnd/mathjax-c.git \
  ea692adccc0eb56ac53261c5880d93094d22e43e
git -C vendor/mathjax-c checkout --detach FETCH_HEAD
case "$edition" in
  cli)  web=OFF; targets=(morph morph-js-runner) ;;
  web)  web=ON;  targets=(morph-fastcgi morph-js-runner) ;;
  both) web=ON;  targets=(morph morph-js-runner morph-fastcgi) ;;
  *) exit 2 ;;
esac
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTS=OFF \
  -DBUILD_FASTCGI="$web"
cmake --build build --parallel 4 --target "${targets[@]}"
```

**组装到用户目录**。下面的命令适用于全新安装。Web 使用仓库自带的控制器管理 nginx、FastCGI 和画布服务。`npm run build` 的 `postbuild` 会生成画布服务。若 nginx 的配置目录不同，按实际位置设置 `nginx_dir`。

```bash
base="$HOME/.local/opt/morph"
mkdir -p "$base" "$HOME/.local/bin"
release=$(mktemp -d "$base/$sha-$edition.XXXXXX")
mkdir "$release/bin"
cp -R build/share "$release/"
cp build/bin/morph-js-runner "$release/bin/"
if [ "$edition" != web ]; then
  cp build/bin/morph "$release/bin/"
  "$release/bin/morph" --help
fi
if [ "$edition" != cli ]; then
  (cd web && npm ci --no-audit --no-fund && npm run build)
  cp build/bin/morph-fastcgi "$release/bin/"
  cp -R web/dist "$release/web"
  cp -R web/relay-dist "$release/"
  cp scripts/morph_web_ports.py scripts/morph_config_env.py "$release/"
  install -m 755 scripts/morph-web.py "$release/morph-web"
  ln -s "$(command -v node)" "$release/bin/node"
  ln -s "$(command -v nginx)" "$release/bin/nginx"
  nginx_dir=/etc/nginx
  if [ "$(uname -s)" = Darwin ]; then nginx_dir="$(brew --prefix)/etc/nginx"; fi
  test -r "$nginx_dir/fastcgi_params"
  cp "$nginx_dir/mime.types" "$release/"
  sed "s|/etc/nginx/fastcgi_params|$nginx_dir/fastcgi_params|g" \
    web/deploy/nginx.conf > "$release/nginx.conf"
  test -s "$release/web/index.html"
  test -s "$release/relay-dist/morph-canvas.cjs"
fi
printf '%s\n' "$release"
```

确认入口路径未被占用，再创建链接。已有安装请按第 3 节处理，保留原链接目标。确保用户下次打开终端也能从 PATH 找到 `~/.local/bin`，避免重复写入 shell 配置。Web 运行时仍需要 Node.js、nginx 和 Python，保留这些依赖。

```bash
if [ "$edition" != web ]; then ln -s "$release/bin/morph" "$HOME/.local/bin/morph"; fi
if [ "$edition" != cli ]; then ln -s "$release/morph-web" "$HOME/.local/bin/morph-web"; fi
export PATH="$HOME/.local/bin:$PATH"
```

## 5. 配置并验证

**先开通模型，再设置环境变量，检查通过后才启动。** 只检查用户选定的入口。两者都装时，分别核对 CLI 和 Web 的配置及启动环境。

### 第一步　请用户开通要用的模型

保留已有配置。用户指定了模型、变量名或配置路径时，以用户的选择为准。新装时若已明确模型，可以直接写入最小配置，文件仅限当前用户读写。

- **CLI** 用 `command -v morph`、`morph --help` 和 `morph --version` 核对路径和版本。默认配置为 `~/.morph/config.toml`。没有配置时运行 `morph setup`，按[配置向导](docs/setup.md)选择角色和模型，凭据来源选环境变量。可以先保存退出，向导不会验证供应商权限。Windows 使用对应的 `.\morph.cmd`。
- **Web** 单独读取 `~/.morph/web/config.toml`，不要整份复制 CLI 配置。文件不存在且用户未指定其他模型时，先按下方默认值检查。本版 `morph-web` 会在首次启动时生成这份配置。使用其他模型时，先按[配置示例](config.toml.example)写好对应配置。

```toml
[model.text]
provider = "openai"
model = "gpt-4o"
api_base = "https://api.openai.com/v1"
api_key_env = "OPENAI_API_KEY"
```

按实际配置向用户列出**用途、供应商、模型或接入点 ID、环境变量名**。普通对话和编程只需文本模型 `[model.text]`。按角色要求和已启用的功能补充图像理解 `[model.vision]`、生图 `[model.image]`、视频 `[model.video]` 和音频 `[model.audio]`。跳过未选中的备选模型。

把对应的供应商入口和模型 ID 发给用户。尚未开通时，请用户在控制台为当前项目开通该模型的 API 调用权限，确认开通后再创建或选用有权限的 API Key。多个模型共用密钥时，逐个确认模型权限，变量只需设置一次。

| 本版常见配置 | 供应商入口 | 模型 ID | 环境变量 |
| --- | --- | --- | --- |
| Web 默认文本配置、CLI 的 OpenAI 文本预设 | [OpenAI API 平台](https://platform.openai.com/api-keys) | `gpt-4o` | `OPENAI_API_KEY` |
| CLI 的 DeepSeek 文本预设 | [DeepSeek 开放平台](https://platform.deepseek.com/api_keys) | `deepseek-flash` | `DEEPSEEK_API_KEY` |
| CLI 的方舟文本预设 | [火山方舟](https://ark.volcengine.com/region:cn-beijing/openManagement) | `doubao-seed-2-0-lite-260428` | `VOLCENGINE_API_KEY` |
| 示例配置中的生图模型 | [火山方舟](https://ark.volcengine.com/region:cn-beijing/openManagement) | `doubao-seedream-5-0-flash-260915` | `VOLCENGINE_API_KEY` |
| 示例配置中的视频模型 | [火山方舟](https://ark.volcengine.com/region:cn-beijing/openManagement) | `doubao-seedance-2-0-mini-260615` | `VOLCENGINE_API_KEY` |

火山方舟用户开通后可到 [API Key 管理](https://ark.volcengine.com/region:cn-beijing/apiKey) 创建密钥。若模型不可用，请用户选择有权调用的模型或接入点，再核对 `provider`、`model`、`api_base` 和 `api_key_env`。不要擅自替换模型。

使用 Web 默认配置时，可以这样提示用户。

> 你的 Web 对话配置使用 OpenAI 的 `gpt-4o`。请先确认项目已开通这个模型，再到 [OpenAI API 平台](https://platform.openai.com/api-keys) 创建或选用密钥，在本机设置 `OPENAI_API_KEY`。设置好后告诉我即可，不要把密钥发到聊天里。

### 第二步　请用户在本机设置环境变量

`api_key_env` 填变量名，密钥值由用户在本机输入。只补缺少的变量。下例使用 `OPENAI_API_KEY`，其他配置请替换为上一步列出的名字。不要把密钥写进命令行、聊天或安装日志，也不要让用户发送管理员密码或登录令牌。

**macOS / Linux（Bash 或 Zsh）** 在启动 Morph 的终端执行，按提示输入密钥并回车，输入时不显示字符。

```bash
printf 'OpenAI API Key > ' && IFS= read -rs OPENAI_API_KEY && export OPENAI_API_KEY && printf '\n'
```

**Windows（[PowerShell 7.1+](https://learn.microsoft.com/zh-cn/powershell/module/microsoft.powershell.utility/read-host#-maskinput)）** 在准备运行 `morph.cmd` 的窗口执行。旧版 PowerShell 可通过 Windows 的用户环境变量设置后重新打开终端。

```powershell
$env:OPENAI_API_KEY = Read-Host 'OpenAI API Key' -MaskInput
```

以上命令只影响当前终端及其子进程。用户在另一个窗口设置的变量不会传回已运行的 Agent。请在同一终端完成检查和启动，或让启动进程重新加载环境。已有配置使用本地 `api_key` 时，保留原凭据来源，无需重复设置变量。

### 第三步　检查通过后再启动

检查每个所需的 `api_key_env` 是否已导出且非空，只报告变量名和检查结果。**缺少任意一项就暂停该入口的启动，列出缺项，等用户补齐后重新检查。** 不要打印变量值或整份环境。用户回复“已设置”后仍要实际检查。

macOS / Linux 用子进程检查导出的变量。按实际配置**只选对应的命令**，检查成功才会执行 `&&` 后的启动命令。CLI 指定了其他配置时，将启动命令换成 `morph -c "$config_path"`。

```bash
# CLI
sh -c ': "${OPENAI_API_KEY:?未设置或为空}"' && morph

# Web
sh -c ': "${OPENAI_API_KEY:?未设置或为空}"' && morph-web start

# 示例：Web 对话用 OpenAI，生图用火山方舟，两项都通过后才启动
sh -c ': "${OPENAI_API_KEY:?未设置或为空}" "${VOLCENGINE_API_KEY:?未设置或为空}"' && morph-web start
```

```powershell
# Windows CLI
if ([string]::IsNullOrWhiteSpace($env:OPENAI_API_KEY)) {
    throw '缺少 OPENAI_API_KEY，暂不启动'
} else {
    .\morph.cmd
}
```

### 启动后验收

环境变量检查只能确认进程能读到密钥。只有实际调用成功才能确认模型可用。先征得用户同意再发送测试请求，调用可能产生费用。

- **CLI** 确认交互界面可以打开。用户允许时，在空目录用 `morph -p "只回复 OK，不调用工具"` 验证一轮回复。Windows 使用对应的 `morph.cmd`。
- **Web** 运行 `morph-web status`，确认 nginx、canvas、fastcgi 都在运行，状态为 `healthy`。使用实际输出的地址作为 `url`，不要猜端口。直接启动 `morph-fastcgi` 无法提供浏览器页面。
  1. 用 `curl --noproxy '*' -fsS "$url/api/health"` 确认 `status` 为 `ok`。打开 `$url/` 和 `$url/signin`，确认网页和静态资源正常。源码版还要核对正在提供的入口文件与本次构建一致。
  2. 若 `setup_required` 为真，让用户在本机页面创建首个管理员账号。登录后验证能进入工作区、打开对话。用户允许时验证一轮模型回复。改配置或环境变量后，确认无活动任务再重启服务。

## 6. 排障和交付

| 现象 | 处理 |
| --- | --- |
| 构建找不到头文件或库 | 检查 CMake ≥ 3.20、libcurl ≥ 7.85 且支持异步 DNS、libuv ≥ 1.44、GNU Readline ≥ 8，以及 Web 的 libfcgi。修正搜索路径后在独立目录重新配置 |
| 已设置变量但检查失败 | 核对 `api_key_env` 的拼写和大小写，确认变量已导出到实际启动进程。切换终端或重启服务时重新检查 |
| 变量检查通过但模型拒绝调用 | 根据供应商返回的错误，核对项目、密钥权限、已开通的模型或接入点 ID 以及 `api_base` |
| Web 无法启动或返回 502 | 看 `~/.morph/web/log/fastcgi.log` 和 `nginx-error.log`，核对 nginx 配置、Unix socket、Node 和画布服务。端口被占用时让控制器自动选择空闲端口 |
| 网页可打开但模型不回复 | 核对 Web 自己的模型配置、变量名和启动环境。直接用 `morph-web` 启动时不会自动读取 Morph.app 的钥匙串 |
| 升级验证失败 | 停止这次启动的组件，恢复原入口和整套发行文件，验证原服务。数据库恢复遵循[维护指南](docs/web-maintenance.md)，不要用备份覆盖用户的新数据 |

验证通过后，只清理本次创建的临时源码和构建目录，保留安装目录与回滚版本。

最后用几行报告 **安装目标、来源和版本、启动入口、实测结果、待办事项**。源码版给出分支或标签及实际提交 SHA。Web 启动后给出可点击的本机地址和 `morph-web start`、`morph-web status`、`morph-web stop`。区分程序已安装、服务健康、账号已初始化和模型已回复。若仍在等用户开通模型或设置变量，明确说明对应入口已安装但尚未启动，列出待开通的模型或缺少的变量名。
