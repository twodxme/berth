.pragma library

// The palette names the service understands, in the order the swatches show
// them, with a sample colour for each. A name's real colour comes from the
// Omarchy theme, which the window does not read, so these stand in for it.
var names = ["red", "orange", "yellow", "green", "cyan", "blue", "magenta", "muted", "foreground"]

var samples = {
    red: "#e67e80", orange: "#e69875", yellow: "#dbbc7f", green: "#a7c080", cyan: "#83c092",
    blue: "#7fbbb3", magenta: "#d699b6", muted: "#9da9a0", foreground: "#e6e2d6"
}

// The colour to draw for a palette name or a "#hex" value; foreground when empty.
function colorOf(value) {
    return samples[value] || value || samples.foreground
}
