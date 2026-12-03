# Draw Magnifier for OBS Studio

Fork of Exeldro's Draw plugin with an output magnifier. Enable **Magnifier** in the Draw dock toolbar, choose from 8 shapes (**Rectangle**, **Rounded Rectangle**, **Circle**, **Ellipse**, **Capsule**, **Diamond**, **Hexagon**, or **Freehand Lasso**), and drag in the Draw preview to choose the output area (hold **Shift** while dragging for a 1:1 aspect ratio). Drag inside an active selection to move it, or drag its 8 handles to resize. The dim overlay, magnification badge, handles, and selection outline appear only in the dock. Adjust the **x** control to set magnification and **x/s** to set zoom-in and zoom-out speed. Only the selected region is magnified in real time on the Program output while the Draw dock stays unzoomed. Turn off **Magnifier** (or use the registered OBS hotkeys) to animate back to the original 1x framing.

This project retains the upstream GPL-2.0 license and attribution. See [LICENSE](LICENSE).

In Studio Mode, the preview remains unzoomed. Triggering any scene transition (or clicking **Take Preview** in the Draw dock toolbar) immediately clears magnification and switches Program cleanly to the unzoomed Preview scene.

# Download

https://obsproject.com/forum/resources/draw.2081/

Upstream source: https://github.com/exeldro/obs-draw

# Build
- Build OBS Studio: https://obsproject.com/wiki/Install-Instructions
- Check out this repository to UI/frontend-plugins/draw
- Add `add_subdirectory(draw)` to UI/frontend-plugins/CMakeLists.txt
- Rebuild OBS Studio

# Donations
https://www.paypal.me/exeldro
