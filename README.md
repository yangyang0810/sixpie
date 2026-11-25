# Sixpie 桌面宠物 (Sixpie Desktop Pet)

基于重点色暹罗猫 **Sixpie** 制作的超轻量级 Windows 单文件桌面宠物（原生 C++ Win32 分层透明窗口 + GDI+，静态编译，无需任何外部运行库）。

## 特性
- **单文件便携**：仅 `SixpiePet.exe`（~1.3 MB），内置 27 帧透明动作精灵图与 4 种猫科音效
- **超低内存占用**：专用内存约 8 MB，稳态 CPU < 1%
- **丰富自主行为**：散步、自然眨眼、好奇盯鼠标、揣手手、舔毛洗脸、伸懒腰打哈欠、蜷缩睡觉、经典眯眼暗中观察、随机猫猫跑酷
- **互动功能**：
  - 左键轻点 / 鼠标轻蹭头部：摸头呼噜 + 飘爱心
  - 左键双击：喵喵叫 + 开心小跳
  - 左键拖拽：拎起后颈晃荡（钟摆物理）+ 松手重力落地
  - 右键菜单 / 托盘菜单：喂小鱼干、喂猫条、摸头、喵喵叫、逗猫激光笔（`ESC` 关闭）、丢毛线球、逗猫棒、舔毛、伸懒腰、揣手手、暗中观察、哄睡觉、猫猫跑酷、体型大小切换、置顶与音效开关

## 编译方式 (MinGW-w64)

```powershell
windres src\resource.rc -O coff -o src\resource.o
g++ -O2 -std=c++17 -mwindows -municode -static -static-libgcc -static-libstdc++ `
    src\main.cpp src\resource.o -o SixpiePet.exe `
    -lgdiplus -lwinmm -lshell32 -lole32 -luser32 -lgdi32
```

## 资源重新生成（可选）

```powershell
python scripts\gen_sounds.py
python scripts\process_sprites.py
```
