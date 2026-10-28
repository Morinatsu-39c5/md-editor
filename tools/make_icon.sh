#!/bin/sh
# make_icon.sh — generates the app icon SVGs and resources/AppIcon.icns.
#
# Follows the macOS (Big Sur and later) app icon template on a 1024×1024
# canvas: an 824×824 body inset 100 px with continuous (superellipse) corners,
# a 10 px / 30 % drop shadow, a soft top highlight, and a simplified design
# for the smallest sizes.  Text is outlined with CoreText (tools/glyphpath.c)
# so the SVGs do not depend on installed fonts.
#
# Needs: clang, rsvg-convert (brew install librsvg), iconutil.
set -e
cd "$(dirname "$0")/.."
OUT=resources/icon
mkdir -p "$OUT" build
clang -O2 -o build/glyphpath tools/glyphpath.c -framework CoreText -framework CoreGraphics -framework CoreFoundation

# Body: 824×824 rounded square at (100,100) with Apple-style continuous
# corners (radius 185.4, 60 % corner smoothing — the construction used to
# reproduce iOS/macOS squircles).
BODY=$(awk 'BEGIN {
    x0 = 100; y0 = 100; w = 824; h = 824; r = 185.4; sm = 0.6; pi = atan2(0, -1);
    rad = pi / 180;
    p = (1 + sm) * r;
    arc = 90 * (1 - sm);
    L = sin(arc / 2 * rad) * r * sqrt(2);
    alpha = (90 - arc) / 2;
    p34 = r * sin(arc / 2 * rad) / cos(arc / 2 * rad);
    c = p34 * cos(alpha * rad);
    d = c * sin(alpha * rad) / cos(alpha * rad);
    b = (p - L - c - d) / 3;
    a = 2 * b;
    printf "M%.2f %.2f", x0 + w - p, y0;
    printf "c%.2f 0 %.2f 0 %.2f %.2f", a, a + b, a + b + c, d;
    printf "a%.2f %.2f 0 0 1 %.2f %.2f", r, r, L, L;
    printf "c%.2f %.2f %.2f %.2f %.2f %.2f", d, c, d, b + c, d, a + b + c;
    printf "L%.2f %.2f", x0 + w, y0 + h - p;
    printf "c0 %.2f 0 %.2f %.2f %.2f", a, a + b, -d, a + b + c;
    printf "a%.2f %.2f 0 0 1 %.2f %.2f", r, r, -L, L;
    printf "c%.2f %.2f %.2f %.2f %.2f %.2f", -c, d, -(b + c), d, -(a + b + c), d;
    printf "L%.2f %.2f", x0 + p, y0 + h;
    printf "c%.2f 0 %.2f 0 %.2f %.2f", -a, -(a + b), -(a + b + c), -d;
    printf "a%.2f %.2f 0 0 1 %.2f %.2f", r, r, -L, -L;
    printf "c%.2f %.2f %.2f %.2f %.2f %.2f", -d, -c, -d, -(b + c), -d, -(a + b + c);
    printf "L%.2f %.2f", x0, y0 + p;
    printf "c0 %.2f 0 %.2f %.2f %.2f", -a, -(a + b), d, -(a + b + c);
    printf "a%.2f %.2f 0 0 1 %.2f %.2f", r, r, L, -L;
    printf "c%.2f %.2f %.2f %.2f %.2f %.2f", c, -d, b + c, -d, a + b + c, -d;
    printf "Z";
}')

# Shared background: body, highlight and inner edge.
background() {
    cat <<EOF
  <defs>
    <linearGradient id="bg" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="#5E8BFF"/>
      <stop offset="0.55" stop-color="#5B50EE"/>
      <stop offset="1" stop-color="#4A27C9"/>
    </linearGradient>
    <radialGradient id="glow" cx="0.5" cy="0" r="0.75">
      <stop offset="0" stop-color="#FFFFFF" stop-opacity="0.32"/>
      <stop offset="1" stop-color="#FFFFFF" stop-opacity="0"/>
    </radialGradient>
    <linearGradient id="ink" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="#FFFFFF"/>
      <stop offset="1" stop-color="#E4E1FF"/>
    </linearGradient>
    <clipPath id="clip"><path d="$BODY"/></clipPath>
    <filter id="shadow" x="-20%" y="-20%" width="140%" height="140%">
      <feGaussianBlur in="SourceAlpha" stdDeviation="10"/>
      <feOffset dy="10"/>
      <feComponentTransfer><feFuncA type="linear" slope="0.3"/></feComponentTransfer>
      <feMerge><feMergeNode/><feMergeNode in="SourceGraphic"/></feMerge>
    </filter>
    <filter id="lift" x="-20%" y="-20%" width="140%" height="160%">
      <feGaussianBlur in="SourceAlpha" stdDeviation="$1"/>
      <feOffset dy="$2"/>
      <feComponentTransfer><feFuncA type="linear" slope="0.28"/></feComponentTransfer>
      <feMerge><feMergeNode/><feMergeNode in="SourceGraphic"/></feMerge>
    </filter>
  </defs>
  <path d="$BODY" fill="url(#bg)" filter="url(#shadow)"/>
  <g clip-path="url(#clip)">
    <rect x="100" y="100" width="824" height="460" fill="url(#glow)"/>
  </g>
  <path d="$BODY" fill="none" stroke="#FFFFFF" stroke-opacity="0.14" stroke-width="3"/>
EOF
}

# Full icon (128 px and up): the word マークダウン in two lines.
{
    echo '<svg xmlns="http://www.w3.org/2000/svg" width="1024" height="1024" viewBox="0 0 1024 1024">'
    echo '  <title>MD Editor — マークダウン</title>'
    background 7 7
    echo '  <g fill="url(#ink)" filter="url(#lift)">'
    printf '    '; ./build/glyphpath HiraginoSans-W8 200 512 368 "マーク" 2>/dev/null
    printf '    '; ./build/glyphpath HiraginoSans-W8 200 512 600 "ダウン" 2>/dev/null
    echo '  </g>'
    # Markdown's down-arrow, as a quiet accent under the word
    echo '  <path d="M492 728h40v38h30l-50 50-50-50h30z" fill="#FFFFFF" fill-opacity="0.5"/>'
    echo '</svg>'
} > "$OUT/AppIcon.svg"

# Simplified icon (16–64 px): a single bold マ with the down-arrow.
{
    echo '<svg xmlns="http://www.w3.org/2000/svg" width="1024" height="1024" viewBox="0 0 1024 1024">'
    echo '  <title>MD Editor — small sizes</title>'
    background 10 10
    echo '  <g fill="url(#ink)" filter="url(#lift)">'
    printf '    '; ./build/glyphpath HiraginoSans-W9 470 418 512 "マ" 2>/dev/null
    echo '    <path d="M650 300h96v232h82L698 692 568 532h82z"/>'
    echo '  </g>'
    echo '</svg>'
} > "$OUT/AppIcon-small.svg"

# Rasterise every size into an .iconset and pack it.
SET=build/AppIcon.iconset
rm -rf "$SET"
mkdir -p "$SET"
render() { # size file
    src="$OUT/AppIcon.svg"
    [ "$1" -le 64 ] && src="$OUT/AppIcon-small.svg"
    rsvg-convert -w "$1" -h "$1" "$src" -o "$SET/$2"
}
for s in 16 32 128 256 512; do
    render "$s" "icon_${s}x${s}.png"
    render "$((s * 2))" "icon_${s}x${s}@2x.png"
done
iconutil -c icns "$SET" -o resources/AppIcon.icns
rsvg-convert -w 1024 -h 1024 "$OUT/AppIcon.svg" -o "$OUT/AppIcon-1024.png"
echo "Wrote $OUT/AppIcon.svg, $OUT/AppIcon-small.svg and resources/AppIcon.icns"

# iPad icon: iOS applies its own rounded mask, so the body fills the whole
# canvas — scaled up by 1024/824, with no margin and no drop shadow.
IOS=ios/MDEditor/Assets.xcassets/AppIcon.appiconset
mkdir -p "$IOS"
sed -e 's|<svg [^>]*>|&<rect width="1024" height="1024" fill="url(#bg)"/><g transform="translate(-124.27 -124.27) scale(1.24272)">|' \
    -e 's|</svg>|</g></svg>|' -e 's| filter="url(#shadow)"||' -e '/stroke-opacity/d' "$OUT/AppIcon.svg" > build/AppIcon-ios.svg
rsvg-convert -w 1024 -h 1024 -b '#5B50EE' build/AppIcon-ios.svg -o "$IOS/AppIcon-1024.png"
echo "Wrote $IOS/AppIcon-1024.png"
