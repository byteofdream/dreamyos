# dreamyOS Night

Original dark pixel-art wallpaper for dreamyOS. It depicts a crescent moon,
layered mountains and a quiet lake, with a small dreamyOS wordmark. The left
side and upper sky leave space for desktop icons and windows.

The artwork is drawn procedurally by generate-wallpaper.py. No external
images, fonts or image-generation models are used.

The design brief was to create a dark 16∶9 pixel-art landscape in navy,
charcoal and muted lavender, with visible square pixels, a limited palette,
hard edges and a discreet dreamyOS wordmark. Smooth gradients, blur, glow,
device mockups and interface elements were excluded.

The source canvas is 480 × 270 pixels with 22 colors. The 1920 × 1080 and
3840 × 2160 PNGs use integer nearest-neighbor scaling. The committed PNGs
are installed directly, so ordinary OS builds need no Pillow dependency.

To regenerate the images with Python and Pillow installed, run

    python3 ports/mate/artwork/generate-wallpaper.py
