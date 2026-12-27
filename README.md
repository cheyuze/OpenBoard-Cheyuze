<p align="center">
  <img src="resources/images/bigOpenBoard.png" width="64" height="64" alt="">
</p>

<h1 align="center">OpenBoard <br>车厘子定制版</h1>

<p align="center">
  <strong>面向理科教师的交互式白板与录课工具</strong><br>
  把板书导出为 PDF，把讲解录成 MP4。
</p>

<p align="center">
  <a href="https://xiwang.cheyuze.top/openboard/"><strong>下载 Windows x64 版</strong></a> ·
  <a href="https://github.com/cheyuze/OpenBoard-Cheyuze/releases/latest">GitHub 下载</a>
</p>

## 用一页白板讲清两种解法

**准备题目**　导入 PDF 试卷或 PPT 课件。只讲一道题时，直接把截图贴到无边画布上。新图片默认放在已有笔迹下方，补图也不会遮住板书。

**现场作图**　用「形状」画一个长方形。选择「多边形阴影」，沿长方形的四条边依次各点一下，再点回起点，围成一个阴影四边形。

**并排板演**　求阴影面积时，先在画布左侧列式，用长方形面积减去四个角上的三角形面积。再选「笔」，按住 <kbd>Shift</kbd> 画出阴影四边形的一条对角线，在右侧把分出的两个三角形的面积相加。

**回看板书**　点「查看全部」，让两种解法同屏显示。学生对哪一步有疑问，点导航缩略图就能跳回那一步。

**分享讲义**　将带批注的板书导出为 PDF，和讲题视频一起发给学生。激光笔的指示轨迹会出现在视频里，讲义上不留痕迹。

<details>
<summary>白板操作速查与课件要求</summary>

- **定位与缩放**　拖动导航缩略图中的蓝框平移画布。按住 <kbd>Ctrl</kbd> 转动鼠标滚轮缩放，双击右下角的百分比恢复到 100%。
- **粘贴图片**　拖动图片顶部调整位置，用方向键微调，拖动四角缩放。按 <kbd>Esc</kbd> 取消本次粘贴。
- **页面比例**　新建白板默认使用「无边全屏白布」，也可选 16:9 或 4:3。已有页面和导入的课件保留原有版式。
- **导入课件**　PPT 按静态页面导入，需要 Microsoft PowerPoint 或 LibreOffice。也可以先转成 PDF 再导入。要演示动画，可在 PowerPoint 中播放并录制放映窗口。

</details>

## 录制白板与桌面

| 范&nbsp;围 | 课堂用法 |
| --- | --- |
| **白板** | 直接在白板上边写边录，带学生逐步推导公式。 |
| **选区** | 选「桌面」→「选区」，用鼠标或手写笔框出一道题和解题区。 |
| **窗口** | 选「桌面」→「窗口」，点选模拟实验或动态几何软件，预览后开录。 |
| **全屏** | 选「桌面」→「全屏」，边放课件边演示网页。可录入摄像头画面，拖动预览框边角调整大小。 |

**声音与保存**　在「声音来源」中选择麦克风、电脑声音或两者混录。录制中可暂停和继续，点「停止」后保存为 MP4（H.264 / AAC）。

**重新讲一遍**　选择「重录」并确认后，软件会丢弃本次未保存的视频，保留当前板书、录制范围和声音设置。

**直播课手写**　开启桌面录制条上的「仅录制」，就能用手写笔直接在直播软件里书写。关闭后可继续用 OpenBoard 批注。

> 全屏桌面录制需要 Windows 10 版本 2004（内部版本 19041）或更新的系统。录制控制条可随时操作，不会出现在成片中。正式上课前，建议用授课设备试录一小段，回放检查画面和声音。

## 下载与升级

下载站和 GitHub 提供相同的 **Windows x64** 安装包，任选其一即可。

- **[定制版下载站](https://xiwang.cheyuze.top/openboard/)**　点击「网站下载安装包」，运行下载的 `.exe` 文件。
- **[GitHub 最新发布](https://github.com/cheyuze/OpenBoard-Cheyuze/releases/latest)**　在页面下方的 **Assets** 中下载以 `-x64.exe` 结尾的安装包。校验值见同页的 `SHA256SUMS.txt`。
- **[百度网盘](https://pan.baidu.com/s/1bM8S8NFruXXRo96MWpLOwA?pwd=8y86)**　提取码 `8y86`。网盘由维护者手动同步，下载前请核对文件名中的版本号。

在软件内选择「检查更新」，会先访问下载站，连接失败时再尝试 GitHub。升级前请保存录好的视频并退出旧版。

## 版本记录

<!-- openboard-release:start -->
**[2.1.0 · 无边画布导航与录制优化](https://github.com/cheyuze/OpenBoard-Cheyuze/releases/tag/v2.1.0)**

2026 年 12 月 22 日发布。新增无边画布导航缩略图，全屏录制桌面时可加入摄像头画面。粘贴图片后能直接调整位置和大小。修复了连续录制时控制条偶尔消失的问题。若历史白板的第一页缺失，软件会尝试打开后续可读页。
<!-- openboard-release:end -->

[完整更新日志](RELEASE_NOTES.md) · [历次发布与对应源码](https://github.com/cheyuze/OpenBoard-Cheyuze/releases)

## 项目与开源许可

OpenBoard 车厘子定制版基于开源项目 [OpenBoard](https://github.com/OpenBoard-org/OpenBoard)，由 **W000210 车禹泽** 个人维护，属于非官方版本。

欢迎通过 [GitHub Issues](https://github.com/cheyuze/OpenBoard-Cheyuze/issues) 或 [cheyuze@gmail.com](mailto:cheyuze@gmail.com) 反馈问题与教学需求。

OpenBoard 源自 Open-Sankoré，后者基于 Uniboard。原项目版权归原作者及贡献者所有，详见[版权声明](COPYRIGHT)。

本项目采用 [GNU 通用公共许可证第 3 版（GNU GPL v3）](LICENSE)，保留 OpenSSL 特别链接例外。Qt、FFmpeg 等第三方组件遵循各自的许可，详见[第三方组件声明](THIRD_PARTY_NOTICES.md)。
