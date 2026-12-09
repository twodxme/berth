import QtQuick
import QtMultimedia

// A key's video animation in the inspector: muted, looping, cropped to fill
// the square like the pad does. Loaded on demand, so a system without
// QtMultimedia still opens the inspector (it shows the first frame instead).
Item {
    id: clip

    property url source
    // It cannot be played here (no backend, a broken or odd file).
    readonly property bool failed: video.error !== MediaPlayer.NoError

    Video {
        id: video
        anchors.fill: parent
        source: clip.source
        muted: true
        loops: MediaPlayer.Infinite
        autoPlay: true
        fillMode: VideoOutput.PreserveAspectCrop
    }
}
