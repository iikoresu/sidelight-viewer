# Sidelight Viewer

A small, lightweight reference image viewer for Windows. Drop your images in, arrange them with the mouse, and keep them in view while you draw.

![Four reference images arranged in Sidelight](docs/screenshot.png)

- One small executable (about 350 KB). No installer and no additional runtime.
- Shows many images at once, each with its own position and size.
- Remembers your layout and restores it the next time you start it.
- Can open images on double-click from Explorer.

## Install

1. Download the zip from the Releases page and extract it to a folder you will keep.
2. Run `Sidelight.exe`.

Requires 64-bit Windows 10 (version 1607 or later) or Windows 11. The executable is not code-signed, so Windows may show a "Windows protected your PC" message. Choose **More info**, then **Run anyway**.

## Use

| To do this | Do this |
|---|---|
| Add images | Drop one or more files from Explorer onto the window |
| Move | Drag the image |
| Resize | Drag a corner or an edge, or use the mouse wheel over the image |
| Bring to front | Click the image |
| Remove from the window | Click the × at its top right, or select it and press Delete (the file itself is not deleted) |

### Open images on double-click

1. Run `Sidelight.exe` once. This adds it to the list of apps that can open images.
2. In Explorer, right-click an image and choose **Open with** > **Choose another app**.
3. Select **Sidelight** and choose **Always**.

Repeat this for each file type, such as `.jpg` and `.png`. Images you open this way are added to the ones already in the window.

## Good to know

- The aspect ratio is always kept.
- JPEG, PNG, BMP, GIF (first frame) and TIFF are supported. WebP and HEIC work if the matching Windows extension is installed.
- Images longer than 4096 pixels on a side are scaled down when loaded, to save memory.
- The layout stores file paths, not copies. If you move or delete a file, its place shows "Can't open file" instead.
- Dropping files does not work if you run Sidelight as administrator.

## What it stores

- Layout: `%LOCALAPPDATA%\SidelightViewer\layout.txt`
- File type registration: under `HKEY_CURRENT_USER`, for your user only

It makes no network connections. To uninstall, run `unregister.bat` and delete the folder. Delete the layout folder above as well if you no longer need it.

## Build

The source is a single C++ file that uses Win32, Direct2D and WIC. With MinGW-w64 (Linux, WSL or MSYS2):

```sh
sudo apt install g++-mingw-w64-x86-64   # Debian / Ubuntu
./src/build.sh                          # creates Sidelight.exe
```

## License

[MIT](LICENSE). The released executable also contains parts of the MinGW-w64 runtime. See [THIRD-PARTY-NOTICES.txt](release/THIRD-PARTY-NOTICES.txt).
