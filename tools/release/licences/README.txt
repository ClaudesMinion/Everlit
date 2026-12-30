Everlit is free software under the GNU General Public License, version 3: Everlit-GPL-3.0.txt. Its source: https://github.com/ClaudesMinion/Everlit

Qt 6.8.3 (https://www.qt.io) is used under the GNU Lesser General Public License, version 3, unchanged, as separate libraries in usr/lib and
usr/plugins. Its source: https://download.qt.io/archive/qt/6.8/6.8.3/. To use a Qt of your own: run the AppImage with --appimage-extract, replace
the libQt6*.so.6 files in squashfs-root/usr/lib and those in usr/plugins, and start squashfs-root/AppRun.

The network's engine and shaders: DLSSNR-RDNA3, MIT, see THIRD_PARTY.md. Dear ImGui, MIT. Python, PSF licence. ICU, Unicode licence. The xcb, xkbcommon and
Wayland libraries, MIT. The AppImage runtime, MIT.

Nothing of NVIDIA's is in this package. The network's weights are made on your computer from your own copy of nvngx_dlssnr.dll. The tables in kit/ and
root/ hold only corrections to those weights: clip steps, rounding corrections, calibration means, and the changed entries XORed with the originals.
