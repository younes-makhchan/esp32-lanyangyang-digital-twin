#!/bin/bash
echo "Installing lv_font_conv..."
npm install -g lv_font_conv@1.5.3
echo "Generating CJK font (this will take a while)..."
lv_font_conv --no-compress --no-prefilter --bpp 1 --size 16 \
  --font /usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf \
  -r 0x20-0x7F -r 0x4E00-0x9FFF --format lvgl -o src/lv_font_cjk_16.c
echo "Done! File size:"
ls -lh src/lv_font_cjk_16.c
