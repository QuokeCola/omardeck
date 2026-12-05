import QtQuick

// The titlebar Omarchy gives windows on a floating workspace (the hyprbars
// plugin), drawn on the window's card. A capture is the window's own pixels, and
// the titlebar is not among them: without this the card stood in for the window
// without it, so it vanished as the overview opened.
//
// Laid out at the window's own size from what the plugin was told (see `bars` in
// app/Deco.js) and scaled with the card. Only to look at: the card's own close
// button and drag do the work.
Item {
  id: bar

  required property var card
  readonly property var overlay: card.overlay
  readonly property var deco: bar.overlay.deco

  // The plugin's buttons, right to left: Omarchy's three (see
  // default/hypr/workspace-modes.lua) unless the note says otherwise (`barButtons`
  // in app/Deco.js).
  readonly property var buttons: bar.deco.barButtons || []
  readonly property bool centred: bar.deco.barAlign === "center"
  readonly property string appName: bar.overlay.appNameFor(bar.card.modelData.appId)
  // The app's icon, as the plugin sizes and spaces it (barDeco.cpp, iconSize and
  // iconSpace): a little taller than the title's letters, a short way before
  // them, the two placed as one; on its own when the title is off.
  // Which file is not known until one loads: the places the plugin looks are
  // tried in its order (`titlebarIconsFor`), and the one that loads is remembered
  // for the app.
  readonly property string appId: bar.card.modelData.appId || ""
  readonly property var iconTries: bar.deco.barIcon === true && bar.visible ? bar.overlay.titlebarIconsFor(bar.appId) : []
  property int iconTry: 0
  onIconTriesChanged: bar.iconTry = 0
  readonly property string iconSource: bar.deco.barIcon !== true ? ""
    : (bar.overlay.titlebarIconFound(bar.appId) || bar.iconTries[bar.iconTry] || "")
  readonly property real iconSize: bar.iconSource !== "" ? Math.max(12, Math.min(20, (bar.card.real.bar || 0) - 12)) : 0
  readonly property real iconSpace: bar.iconSize > 0 ? bar.iconSize + Math.round(bar.deco.barPadding * 0.6) : 0

  visible: bar.card.barH > 0.5
  x: 0
  y: -bar.card.barH
  width: bar.card.width
  height: bar.card.barH
  opacity: bar.card.real.opacity ?? 1

  Rectangle {
    id: face
    width: Math.max(1, bar.card.real.w)
    height: Math.max(1, bar.card.real.bar || 0)
    transformOrigin: Item.TopLeft
    scale: bar.card.width / face.width
    color: bar.card.focusedWindow ? bar.deco.barColor : bar.deco.barColorInactive
    // The card's own corner, whatever size the card is drawn at (the face is laid
    // out at the window's size and scaled), and a little tighter than it: the bar
    // then runs just under the border's rounded corner. Cut to the very same arc,
    // the two antialias apart, and a dark seam of the shadow shows between them.
    readonly property real corner: Math.max(0, bar.card.radius - 1.5) / Math.max(0.01, face.scale)
    topLeftRadius: face.corner
    topRightRadius: face.corner

    Image {
      visible: bar.iconSize > 0 && status === Image.Ready
      source: bar.iconSource
      onStatusChanged: {
        if (status === Image.Error && bar.iconTry < bar.iconTries.length - 1) bar.iconTry++
        else if (status === Image.Ready && bar.appId !== "") bar.overlay.setTitlebarIconFound(bar.appId, String(source))
      }
      width: bar.iconSize
      height: bar.iconSize
      sourceSize: Qt.size(64, 64)
      smooth: true
      mipmap: true
      asynchronous: true
      anchors.verticalCenter: parent.verticalCenter
      // With the title: just before its first letter. Without: where the title
      // would be, in the middle of the bar or at its left.
      x: Math.round(title.visible
          ? title.x + (bar.centred ? Math.max(0, (title.width - title.contentWidth) / 2) : 0) - bar.iconSpace
          : (bar.centred ? (face.width - bar.iconSize) / 2 : bar.deco.barPadding))
    }

    Text {
      id: title
      textFormat: Text.PlainText
      visible: bar.deco.barTitle
      // In the middle of the bar, as the plugin has it, and so kept clear of the
      // buttons on both sides; or from the left edge up to them.
      anchors.left: parent.left
      anchors.leftMargin: (bar.centred ? glyphs.width + 2 * bar.deco.barPadding : bar.deco.barPadding) + bar.iconSpace
      anchors.right: glyphs.left
      anchors.rightMargin: bar.deco.barPadding
      anchors.verticalCenter: parent.verticalCenter
      horizontalAlignment: bar.centred ? Text.AlignHCenter : Text.AlignLeft
      font.weight: bar.deco.barWeight
      // What the real bar says: the app's name, and the window's title only when
      // no launcher claims it. The card's caption has the title.
      text: bar.appName !== "" ? bar.appName
          : (bar.card.modelData.top ? (bar.card.modelData.top.title || "") : (bar.card.modelData.title || ""))
      elide: Text.ElideRight
      color: bar.deco.barText
      font.family: bar.deco.barFont
      font.pixelSize: bar.deco.barTextSize
    }

    Row {
      id: glyphs
      anchors.right: parent.right
      anchors.rightMargin: bar.deco.barPadding
      anchors.verticalCenter: parent.verticalCenter
      spacing: bar.deco.barButtonPadding
      layoutDirection: Qt.RightToLeft

      Repeater {
        model: bar.buttons
        Item {
          id: button
          required property var modelData
          readonly property bool round: bar.deco.barShape === "circle"
          width: modelData.size
          height: modelData.size
          // The disc of a round button, at rest: the pointer is never on a card's.
          Rectangle {
            visible: button.round
            anchors.centerIn: parent
            width: bar.deco.barDot
            height: width
            radius: width / 2
            color: bar.card.focusedWindow ? bar.deco.barRest : bar.deco.barRestInactive
          }
          Text {
            anchors.fill: parent
            opacity: button.round && !bar.card.focusedWindow ? 0.6 : 1
            textFormat: Text.PlainText
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            text: button.modelData.icon
            color: (button.round && bar.deco.barGlyphRest) || button.modelData.fg || bar.deco.barText
            font.family: bar.deco.barFont
            font.pixelSize: Math.round(button.modelData.size * (button.round ? 0.5 : 0.7))
          }
        }
      }
    }
  }
}
