.pragma library

// Every grey the window draws, in one place. The text greys (text*) read
// at 4.5:1 or better on the window's colour (a test checks it); the shades
// are surfaces, borders, shadows and the drawing of the pad itself, named
// by their red channel so near-identical ones are not added twice.

// The window behind everything.
var window = "#0e0e10"

// Text, brightest first.
var textWhite = "#ffffff"
var text = "#f2f2f5"
var textSoft = "#ececf0"
var textMenu = "#e8e8ec"
var textPressed = "#d8d8de"
var textBody = "#d0d0d6"
var textSecondary = "#c7c7cc"
var textDim = "#9a9aa2"
var textHint = "#8e8e93"
// Disabled controls and missing values: the dimmest text, still readable.
var textDisabled = "#7c7c84"

// Black, and the dark veils laid over the window.
var black = "#000000"
var veil = "#99000000"
var scrim = "#a0000000"

// Surfaces, borders and the pad's drawing, darkest first.
var shade02 = "#020203"
var shade05 = "#050506"
var shade0b = "#0b0b0d"
var shade0c = "#0c0d10"
var shade11 = "#111215"
var shade12 = "#121215"
var shade14 = "#141417"
var shade18 = "#18181c"
var shade1b = "#1b1b1e"
var shade1c = "#1c1c21"
var shade1d = "#1d1d21"
var shade21 = "#212126"
var shade23 = "#232328"
var shade24 = "#24242a"
var shade25 = "#25262a"
var shade26 = "#26272b"
var shade2a = "#2a2b2f"
var shade2b = "#2b2c30"
var shade2c = "#2c2c33"
var shade30 = "#303037"
var shade34 = "#34343b"
var shade3a = "#3a3b40"
var shade3b = "#3b3c41"
var shade3c = "#3c3d43"
var shade3e = "#3e3f45"
var shade45 = "#45474d"
var shade4a = "#4a4c52"
var shade4b = "#4b4c52"
var shade5a = "#5a5b60"
var shade5e = "#5e5f66"
var shade64 = "#64656b"
var shade6b = "#6b6d74"
var shade6d = "#6d6f76"
var shade8a = "#8a8c93"
var shade8c = "#8c8e95"
