import QtQuick

// Things that went wrong, stacked above the pad (which moves down to make
// room, so nothing is ever covered): the service's error and warning, then
// the window's own problem. More than one shows only the first, saying how
// many more there are; "Show all" unfolds them.
Column {
    id: stack

    property int unit: 8
    property string serviceError: ""
    property string serviceWarning: ""
    property string problem: ""
    property bool expanded: false

    // The window's own problem was closed.
    signal problemDismissed()

    readonly property var banners: [errorBanner, warningBanner, problemBanner]
    readonly property int count: (errorBanner.shown ? 1 : 0) + (warningBanner.shown ? 1 : 0)
                                 + (problemBanner.shown ? 1 : 0)
    // The banner that stays when they are folded.
    readonly property Item first: errorBanner.shown ? errorBanner : warningBanner.shown ? warningBanner
                                : problemBanner.shown ? problemBanner : null
    readonly property bool folding: count > 1 && !expanded

    objectName: "bannerStack"
    // Down to one: nothing left to unfold, and the next pile starts folded.
    onCountChanged: if (count < 2) expanded = false

    ErrorBanner {
        id: errorBanner
        objectName: "serviceErrorBanner"
        width: parent.width
        unit: stack.unit
        text: stack.serviceError
        folded: stack.folding && stack.first !== errorBanner
        more: stack.folding && stack.first === errorBanner ? stack.count - 1 : 0
        expanded: stack.expanded && stack.count > 1 && stack.first === errorBanner
        onExpandToggled: stack.expanded = !stack.expanded
    }
    ErrorBanner {
        id: warningBanner
        objectName: "serviceWarningBanner"
        width: parent.width
        unit: stack.unit
        text: stack.serviceWarning
        warning: true
        folded: stack.folding && stack.first !== warningBanner
        more: stack.folding && stack.first === warningBanner ? stack.count - 1 : 0
        expanded: stack.expanded && stack.count > 1 && stack.first === warningBanner
        onExpandToggled: stack.expanded = !stack.expanded
    }
    ErrorBanner {
        id: problemBanner
        objectName: "problemBanner"
        width: parent.width
        unit: stack.unit
        text: stack.problem
        folded: stack.folding && stack.first !== problemBanner
        more: stack.folding && stack.first === problemBanner ? stack.count - 1 : 0
        expanded: stack.expanded && stack.count > 1 && stack.first === problemBanner
        onExpandToggled: stack.expanded = !stack.expanded
        onDismissed: stack.problemDismissed()
    }
}
