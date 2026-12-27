# OpenBoard 正式版发布指南

版本号只在准备时输入一次。程序和安装包跟随 `version.txt`，仓库首页与客户端更新入口跟随已通过校验的正式版。**公开发布仍由维护者确认。**

## 首次准备

在 Windows 构建机的仓库根目录执行以下命令。沿用项目现有的 Qt、MSVC、FFmpeg 和 Inno Setup 环境，另需 Git、Python 3.10 或更新版本。使用自动草稿时还需登录 [GitHub CLI](https://cli.github.com/manual/gh_release_create)。

```bat
python -m pip install --require-hashes --only-binary=:all: --no-deps -r release_scripts\publish\requirements-release.txt
```

## 发布流程

### 1. 写本版说明并设置版本

在 [RELEASE_NOTES.md](../../RELEASE_NOTES.md) **顶部新增**以下区块，保留下方的历史记录。用实际内容替换示例文字。标题和摘要各占一行，每条更新用一行列表项，最多 28 条。

```markdown
# OpenBoard 车厘子定制版 未发布

## 这次更新的主题

用一句话告诉老师，这次更新能解决什么问题。

- 说明老师可以怎样使用一项新功能。
- 说明修复了哪个课堂使用问题。

---

```

将 `X.Y.Z` 换成新版本号，省略前缀 `v`。

```bat
python -B release_scripts\publish\release.py prepare X.Y.Z
git diff -- version.txt vcpkg.json RELEASE_NOTES.md resources/startupHints/index.html
```

脚本将版本写入构建配置、依赖清单和本版标题，并同步启动页的版本、标题和导语。检查说明和使用技巧后，把本次源代码与这四个文件一同提交并推送到 GitHub。若本版文案有变动，可在构建前用相同版本号重新执行 `prepare`。此时首页和根目录 `update.json` 仍指向上一正式版。

### 2. 生成并验证四个附件

```bat
release_scripts\windows\build-team-edition.bat public
```

公开安装包采用独立的 AppId。原有的无参数命令仍构建单独的 `-full-x64.exe`。若 Inno Setup 路径不同，可预先设置 `INNO_EXE`。预定隔日发布时可在 `public` 后加北京时间的计划日期 `YYYY-MM-DD`，默认按构建当天填写清单。

打包流程会检查已编译程序、启动页和安装包的 Windows 版本信息。它从已提交的源码生成单层目录的 ZIP，并在 `install\win32\assets\vX.Y.Z\` 下生成以下文件。

| 文件 | 来源 |
| --- | --- |
| `OpenBoard-cheyuze-X.Y.Z-x64.exe` | 公开安装包，名称、安装界面、文件版本和产品版本一致 |
| `OpenBoard-cheyuze-X.Y.Z-source.zip` | 构建提交的 `git archive`，保留提交标识、版权和协议 |
| `update.json` | 实际安装包大小、两个文件的 SHA-256、版本化链接与本版说明 |
| `SHA256SUMS.txt` | 安装包校验值，兼容原有更新服务 |

如需对已签名的公开安装包重新计算校验值，可在同一提交下执行 `python -B release_scripts\publish\release.py bundle --installer "安装包路径" --output "新的输出目录"`。脚本拒绝覆盖既有目录。

### 3. 核对草稿并公开发布

```bat
python -B release_scripts\publish\release.py draft
```

该命令会复核附件，使用构建提交作为目标，在 `cheyuze/OpenBoard-Cheyuze` 创建 **草稿**，自动填写标签、标题和说明，只上传上表四个文件。自定义输出目录时追加 `--directory "输出目录"`。也可在 GitHub 手动建立草稿，标签使用 `vX.Y.Z`，目标选打包命令输出的提交。

确认安装、升级、启动页和下载内容无误后，在 GitHub 发布为最新正式版。草稿和预发布版不会更新网站或首页。

## 自动同步和恢复

[发布工作流](../../.github/workflows/sync-website-release.yml) 先核对最新正式版、标签提交、源码版本、Windows 文件属性、附件校验值和 README 标记，再调用原有受限上传通道。官网清单必须与发布附件逐字节相同，安装包必须支持断点续传。

官网通过验证后，另一个任务会取回清单、复核 SHA-256，并在 `main` 上一次性提交根目录 `update.json` 和 README 中 `openboard-release:start` 与 `openboard-release:end` 之间的版本记录。首页日期使用 GitHub 实际发布时间，按北京时间显示。简介、下载说明、版权和历史记录不参与回写。百度网盘仍需人工同步。

如果网站已成功而仓库回写因并发提交或权限问题失败，请在修复原因后，从 Actions 的 **Sync release to update website** 选择 `main` 并填入最新正式版的标签重试。相同内容不会重复提交。仅回写任务需要 `contents: write`，常规推送无法覆盖并发提交。若已发布的附件本身有误，请递增版本重新打包。

### 本地检查

```bat
python -B release_scripts\publish\release.py check
python -B -m unittest discover -s release_scripts\publish
```

## Website operations

CI verifies the GitHub asset, then sends only the small manifest/checksum bundle
over restricted SSH (`fetch v...`). The server pulls the **payload only** over
HTTPS using the existing fixed mirrors, with direct GitHub as a fallback. Each
payload is checked against the CI-supplied digest and size before publication;
mirrors are never trusted to supply metadata. This avoids the server's slow SSH
bulk-transfer path. `send-release.py` without `--server-pull` retains the original
full-bundle upload protocol for other environments.

### Publication contract

- `version`, filename, tag, `websiteUrl`, `githubUrl`, `url`, `size`, SHA-256 and
  `SHA256SUMS.txt` must agree. Keep `url` as the GitHub URL for older clients.
- New clients check the website first, fall back to GitHub metadata, and let the
  user choose website, GitHub or the manually maintained Baidu share.
- The receiver streams into a private staging directory, rejects links/path
  traversal/unexpected files, checks SHA-256, installs an immutable version
  directory, and publishes the current manifest last. It refuses downgrades and
  different contents for an existing version. Failed uploads leave the previous
  published release available.
- Do not commit upload credentials. `OPENBOARD_PUBLISH_SSH_KEY` is a repository
  secret; `OPENBOARD_PUBLISH_HOST`, `OPENBOARD_PUBLISH_USER` and
  `OPENBOARD_PUBLISH_KNOWN_HOSTS` are repository variables.
- The dedicated `openboard-publisher` account has no sudo access. Its authorized
  key forces `/usr/bin/python3 /usr/local/lib/openboard-publish.py`, with forwarding,
  agent forwarding, PTY and user RC disabled. The receiver is root-owned; only
  `/opt/platform/proxy/site/openboard` and its private staging area are writable.
- Caddy serves only `/openboard` and `/openboard/*` before the website's login
  middleware. Other paths retain the original authentication behavior. Current
  metadata is `no-store`; versioned packages support Range/206 resume.
- Baidu uploads remain manual. Never claim its package is current without
  checking it. This workflow does not modify the share.

### Recovery

Retry an interrupted workflow with the same tag. Do not delete or replace an
existing version to force publication; build a new patch version. Restoring an
older `update.json` is a separate, intentional server-admin operation, not allowed
through the restricted CI key. Server configuration backups are retained under
`/opt/platform/backups/openboard-191-*`.

The receiver has a 25-minute hard deadline and unwinds private staging/locks on
termination. An upload that times out does not change the currently published
version; retry it from the workflow page after checking network connectivity.

The static service shares server bandwidth with teaching tools. Monitor egress
and move package storage behind a CDN/object store if download traffic grows.
