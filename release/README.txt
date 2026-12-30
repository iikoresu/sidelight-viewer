Sidelight
=========

A lightweight reference image viewer for Windows 10 (1607 or later)
and Windows 11, x64.

Extract the ZIP and run Sidelight.exe. Windows may show a warning
because the app is unsigned.

Drag a few images from File Explorer into the window. Drop several
at once to arrange them in a grid. If drag and drop doesn't work,
make sure you're running Sidelight without administrator privileges.

Controls
--------
Move             Drag an image.
Zoom             Point at a detail and turn the mouse wheel.
Resize           Drag an edge or corner.
Bring to front   Click the image.
Remove           Select an image and press Delete. The file stays on disk.
Grayscale        Right-click an image and choose "Show in grayscale".
                 Choose "Show in color" to go back. The file is not changed.
Full screen      Press F11, or right-click the window or its title bar.
                 Press F11 or Esc to go back.

To add a file from Explorer, right-click it and choose Open with >
Sidelight. You can also set Sidelight as the default for that file type.

Image formats
-------------
JPEG, PNG, BMP, GIF (first frame) and TIFF (first page).
WebP and HEIC require the corresponding Windows codecs.
The display copy is limited to 4,096 pixels on the long side.

Saved layout
------------
Sidelight restores your layout when you reopen it. It saves file paths,
positions and sizes in %LOCALAPPDATA%\SidelightViewer\layout.txt.
It makes no copies of your images and no network requests.

If you move or rename an image, remove the "Can't open file" placeholder
and drop the file back in.

Update or uninstall
-------------------
To update, close Sidelight and replace the app files with the contents
of the new ZIP. Your layout is kept.

To uninstall, close Sidelight and run unregister.bat to remove its
Open with entries for your account. Then delete the app folder.
Delete %LOCALAPPDATA%\SidelightViewer too if you no longer need the layout.

https://github.com/iikoresu/sidelight-viewer
MIT license. See LICENSE.txt and THIRD-PARTY-NOTICES.txt.
