wallpick/
├── config.mk        # 编译配置
├── Makefile         # 构建（自动下载 stb_image.h）
├── stb_image.h      # 单头文件图片解码库
├── wallpick.c       # 主程序 (457行)
└── wallpick         # 编译产物 (80K)
用法
wallpick ~/Pictures/wallpapers    # 打开壁纸浏览器
wallpick -v                       # 查看版本
- 方向键 / 滚轮：导航
- 鼠标左键：点击选中，再次点击确认
- Enter：确认，输出路径到 stdout，退出 (exit 0)
- Escape 或 关闭窗口：取消 (exit 1)
dwm 集成
1. 加一个 wrapper 脚本（例如 ~/.local/bin/wallpick.sh）：
#!/bin/sh
path=$(wallpick ~/Pictures/wallpapers) && feh --bg-fill "$path"
2. dwm 加 key binding（config.def.h）：
static const char *wallpickcmd[] = { "/bin/bash", "-c", "wallpick.sh", NULL };
// 在 keys[] 数组中：
{ MODKEY, XK_F2, spawn, {.v = wallpickcmd } },
然后 rm config.h && make clean install 即可。