.pragma library

// A window class as people know the app: the last part of a reverse-domain
// class, words split at - and _, each starting with a capital
// ("code" -> "Code", "org.gnome.Nautilus" -> "Nautilus",
// "google-chrome" -> "Google Chrome").
function label(appClass) {
    const parts = String(appClass || "").split(".")
    const last = parts[parts.length - 1]
    return last.split(/[-_]+/).filter(w => w !== "")
               .map(w => w.charAt(0).toUpperCase() + w.slice(1)).join(" ")
}
