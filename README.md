# Sidelight

A free, lightweight reference image viewer for Windows.

Drop in your references, arrange them side by side, and zoom in on any one of them. Sidelight remembers your layout.

**[Download for Windows](https://github.com/iikoresu/sidelight-viewer/releases/latest)** · 360 KB executable · No installer

![Animated example of arranging and resizing art references in Sidelight](docs/demo.gif)

[Try the interactive preview](https://iikoresu.github.io/sidelight-viewer/) · [View a screenshot](docs/screenshot.png)

## Get started

1. On the [latest release page](https://github.com/iikoresu/sidelight-viewer/releases/latest), find **Assets** and download the ZIP that starts with `Sidelight-`.
2. Extract it and run `Sidelight.exe` on Windows 10 (1607 or later) or Windows 11, x64.
3. Drag images from File Explorer into the window. Drop several at once to arrange them in a grid.

Windows may show a warning because the app is unsigned. Run Sidelight as a regular user so drag and drop works.

## Controls

| Action | How |
| --- | --- |
| Move | Drag an image. |
| Zoom | Point at a detail and turn the mouse wheel. |
| Resize | Drag an edge or corner. The aspect ratio stays the same. |
| Bring to front | Click the image. |
| Remove | Click **×** or press **Delete** with the image selected. The file stays on disk. |
| Grayscale | Right-click an image and choose **Show in grayscale**. Choose **Show in color** to go back. The file is not changed. |
| Full screen | Press **F11**, or right-click the window or its title bar. Press **F11** or **Esc** to go back. |

Sidelight opens JPEG, PNG, BMP, GIF (first frame) and TIFF (first page). WebP and HEIC require the corresponding Windows codecs. Large images are scaled down to 4,096 pixels on the long side for display.

## Open images from Explorer or PowerShell

After the first launch, choose **Open with → Sidelight** in Explorer to add an image to the current window. To open images by double-clicking, set Sidelight as the default for that file type.

In PowerShell, run this from the app folder with your own file paths.

```powershell
.\Sidelight.exe "C:\Art\hand pose.jpg" "C:\Art\palette.png"
```

## Saved layout

Sidelight makes no network requests. It saves file paths, positions and sizes in `%LOCALAPPDATA%\SidelightViewer\layout.txt` without copying your images.

If you move or rename an image, remove the **Can't open file** placeholder and drop the file back in.

- **Update** — Close Sidelight and replace the app files. Your layout is kept.
- **Uninstall** — Close Sidelight, run `unregister.bat` to remove its **Open with** entries for your account, then delete the app folder. To clear the layout too, delete `%LOCALAPPDATA%\SidelightViewer`.

## Build from source

[The viewer](src/main.cpp) uses C++17, Win32, Direct2D and WIC. Build with MinGW-w64 on Linux, WSL or MSYS2. On Debian or Ubuntu, run these commands from the repository root.

```sh
sudo apt install g++-mingw-w64-x86-64
./src/build.sh
```

The script creates `Sidelight.exe` in the repository root.

## License

[MIT](LICENSE). The executable includes parts of the MinGW-w64 runtime. See [third-party notices](release/THIRD-PARTY-NOTICES.txt).
