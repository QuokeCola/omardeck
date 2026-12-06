import QtQuick
import Quickshell
import Quickshell.Io
import Quickshell.Hyprland
import "." as Plugin
import "Model.js" as Model
import "components"

// The archive, mounted once for the shell.
//
// Omarchy builds a bar per monitor. If the watcher and the in-memory list
// lived on the widget, each screen would have its own lastSeen and its own
// entries, and marking read or clearing on one would leave the other as it
// was. The on-disk store is already shared; this is the QML owner of the
// processes that talk to it.
Item {
  id: root
  width: 0
  height: 0
  visible: false

  property var shell: null
  property var manifest: null
  property var pluginRegistry: null
  property var barWidgetRegistry: null
  property string omarchyPath: ""

  property int keepDays: 30
  property int maxItems: 1000
  property bool showPreview: true
  property int pageSize: 500

  BrowserIcons { id: browserIcons; onUpdated: root.browserIconsUpdated() }
  signal browserIconsUpdated()
  function faviconSource(row) { return row ? browserIcons.source(row) : "" }
  function warmBrowserIcons(rows) { browserIcons.warm(rows) }

  property var entries: []
  // The archive listing the entries were last taken from, or matched. Any other
  // change to them forgets it. A reread that returns the same text is then known
  // to change nothing without parsing and comparing 500 entries, which costs a
  // couple of frames just as the sheet opens.
  property string listedText: ""
  onEntriesChanged: listedText = ""
  // Keep removals authoritative while watcher events and older reads drain.
  // The disk store retains the same tombstones across shell restarts.
  property var removedKeys: ({})
  property double lastSeen: 0
  property bool loaded: false
  property bool loadPending: false
  property string loadError: ""
  property int archiveRevision: 0
  property int listRevision: 0
  property int listLoadCount: 0
  property string removalError: ""
  property var pendingRemovalKeys: []
  property var activeRemovalKeys: []

  readonly property bool watching: watchProc.running

  readonly property var unreadState: Model.unreadState(entries, lastSeen)
  readonly property int unread: unreadState.unread
  readonly property bool hasCriticalUnread: unreadState.hasCriticalUnread

  readonly property string script:
    Qt.resolvedUrl("bin/notification-center").toString().replace(/^file:\/\//, "")

  readonly property var storeEnvironment: ({
    "NC_KEEP_DAYS": String(root.keepDays),
    "NC_MAX_ITEMS": String(root.maxItems),
    "NC_PREVIEWS": root.showPreview ? "1" : "0"
  })

  property string focusError: ""
  property var focusEntry: null
  property bool openingFile: false
  signal focusCompleted()

  // Auto opens the picture a row is about and otherwise focuses its sender;
  // withFile === false always focuses the sender. Archived sender commands are never run.
  function focusNotification(row, withFile) {
    if (focusProc.running || !row || !/^[0-9]+-[0-9]+$/.test(String(row.key))) return
    focusError = ""
    focusEntry = row
    openingFile = false
    var command = withFile === false ? null : Model.fileCommand(row)
    if (!command) { focusSendingApp(); return }
    openingFile = true
    var helper = decodeURIComponent(Qt.resolvedUrl("bin/open-notification-image").toString().replace(/^file:\/\//, ""))
    focusProc.command = ["bash", helper, command[0] === "tensaku-edit" ? "edit-screenshot" : "view-image", command[1]]
    focusProc.running = true
  }

  function focusSendingApp() {
    // The stock helper treats names as regexes; allow only literal app names.
    if (!/^[A-Za-z0-9][A-Za-z0-9 ._-]{0,63}$/.test(focusEntry.app)) {
      focusError = "Could not identify the sending app."
      focusEntry = null
      return
    }
    var directory = root.omarchyPath || Quickshell.env("OMARCHY_PATH")
    var helper = decodeURIComponent(Qt.resolvedUrl("bin/focus-notification-app").toString().replace(/^file:\/\//, ""))
    focusProc.command = ["bash", helper, directory, focusEntry.app.replace(/\./g, "\\.")]
    focusProc.running = true
  }

  function finishFocus(exitCode, exitStatus) {
    if (exitCode === 0 && exitStatus === 0) { root.remove(focusEntry.key); root.focusCompleted() }
    else if (!openingFile && exitCode === 3 && exitStatus === 0) {
      // Background senders often have no window; retain history without an error.
      focusError = ""
    } else {
      focusError = openingFile ? "Could not open the image. Check that the file and its app are available, then try again."
                              : "Could not focus the sending app. Open the app and try again."
      console.warn(openingFile ? "Notification image opening failed:" : "Notification focus failed:", exitCode, exitStatus)
    }
    focusEntry = null
  }

  Process {
    id: focusProc
    stdout: StdioCollector {}
    stderr: StdioCollector {}
    onExited: function(exitCode, exitStatus) { root.finishFocus(exitCode, exitStatus) }
  }

  signal entryAdded(var entry)
  signal entriesReset()

  function storeCommand(args) {
    return [root.script].concat(args)
  }

  function differsFrom(data) {
    return JSON.stringify(data) !== JSON.stringify(entries)
  }

  function load() {
    if (listProc.running) { loadPending = true; return }
    loadPending = false
    listRevision = archiveRevision
    listLoadCount++
    listProc.command = root.storeCommand(["list", String(root.pageSize)])
    listProc.running = true
  }

  function readSeen() {
    if (seenProc.running) return
    seenProc.command = root.storeCommand(["seen"])
    seenProc.running = true
  }

  function markSeen() {
    var stamp = Date.now()
    root.lastSeen = stamp
    if (markProc.running) return
    markProc.command = root.storeCommand(["seen", String(stamp)])
    markProc.running = true
  }

  function remove(key) {
    removeMany([key])
  }

  function removeMany(keys) {
    var queued = pendingRemovalKeys.slice()
    for (var i = 0; i < keys.length; i++) {
      var key = String(keys[i] || "")
      if (!key || removedKeys[key]) continue
      removedKeys[key] = true
      queued.push(key)
    }
    if (queued.length === pendingRemovalKeys.length) return
    // Capture exact keys before watcher updates; later arrivals from the same app survive.
    pendingRemovalKeys = queued
    entries = visibleEntries(entries)
    entriesReset()
    startRemoval()
  }

  function startRemoval() {
    if (removeProc.running || pendingRemovalKeys.length === 0) return
    activeRemovalKeys = pendingRemovalKeys
    pendingRemovalKeys = []
    removalError = ""
    removeProc.command = storeCommand(["remove"].concat(activeRemovalKeys))
    removeProc.running = true
  }

  Process {
    id: removeProc
    stderr: StdioCollector { id: removeErrors }
    onExited: function(exitCode, exitStatus) {
      if (exitCode !== 0 || exitStatus !== 0) {
        // Release failed tombstones so a reload can restore entries for a retry.
        for (var i = 0; i < root.activeRemovalKeys.length; i++)
          delete root.removedKeys[root.activeRemovalKeys[i]]
        root.removalError = "Could not dismiss notifications. Try again."
        console.warn("Notification dismissal failed:", removeErrors.text)
        root.load()
      }
      root.activeRemovalKeys = []
      root.startRemoval()
    }
  }

  // Ordinary plugins use the public IPC commands, not the bar-only service proxy.
  property bool doNotDisturb: false
  property bool dndKnown: false
  property string dndError: ""
  readonly property bool dndBusy: dndProc.running

  function refreshDnd() {
    if (dndProc.running) { dndRefresh.restart(); return }
    dndProc.command = ["omarchy-shell", "notifications", "isDnd"]
    dndProc.running = true
  }

  function toggleDnd() {
    if (dndProc.running) return
    // Toggle in the daemon so a concurrent external change cannot invert stale UI state.
    dndProc.command = ["omarchy-shell", "notifications", "toggleDnd"]
    dndProc.running = true
  }

  function applyDndResult(exitCode, exitStatus, output) {
    var state = String(output || "").trim()
    if (exitCode === 0 && exitStatus === 0 && (state === "on" || state === "off")) {
      doNotDisturb = state === "on"
      dndKnown = true
      dndError = ""
      return
    }
    dndError = "Could not update notification silencing. Try again."
    console.warn("Notification silencing command failed:", exitCode, exitStatus)
  }

  Process {
    id: dndProc
    stdout: StdioCollector { id: dndOutput }
    stderr: StdioCollector {}
    onExited: function(exitCode, exitStatus) { root.applyDndResult(exitCode, exitStatus, dndOutput.text) }
  }

  Timer { id: dndRefresh; interval: 200; onTriggered: root.refreshDnd() }

  // Detached, like remove and seed above it: a clear that arrives while the
  // previous one is still running used to return early and never happen, so
  // the list came back on the next sync and the button looked broken.
  function clearAll() {
    entries = []
    entriesReset()
    Quickshell.execDetached(root.storeCommand(["clear"]))
  }

  function absorb(line) {
    var entry
    try {
      entry = JSON.parse(line)
    } catch (e) {
      return
    }
    if (entry && entry.event === "storeChanged") { archiveRevision++; reloadArchive.restart(); return }
    if (entry && entry.event === "dndChanged") { dndRefresh.restart(); return }
    if (entry && entry.event === "seenChanged") { root.readSeen(); return }
    if (!entry || !entry.key) return
    if (removedKeys[String(entry.key)]) return
    for (var i = 0; i < entries.length; i++) {
      if (entries[i].key !== entry.key) continue
      if (JSON.stringify(entries[i]) === JSON.stringify(entry)) return
      archiveRevision++
      var updated = entries.slice()
      updated[i] = entry
      entries = updated
      entriesReset()
      return
    }
    archiveRevision++

    var next = [entry].concat(entries)
    if (next.length > pageSize) next = next.slice(0, pageSize)
    entries = next
    entryAdded(entry)
  }

  function visibleEntries(data) {
    return data.filter(function(entry) {
      return !root.removedKeys[String(entry.key)]
    })
  }

  Process {
    id: watchProc
    command: root.storeCommand(["watch"])
    environment: root.storeEnvironment
    running: true
    stdout: SplitParser {
      onRead: function(line) { root.absorb(line) }
    }
    onExited: restartWatch.restart()
  }

  Timer {
    id: restartWatch
    interval: 30000
    onTriggered: if (!watchProc.running) watchProc.running = true
  }

  Timer { id: reloadArchive; interval: 75; onTriggered: root.load() }

  Process {
    id: listProc
    environment: root.storeEnvironment
    onExited: function(exitCode, exitStatus) {
      if (exitCode !== 0 || exitStatus !== 0) root.loadError = "Could not refresh notification history. Reopen the center to retry."
      if (root.loadPending) reloadArchive.restart()
    }
    stdout: StdioCollector {
      onStreamFinished: {
        // A watcher event newer than this read wins; reconcile again after the read drains.
        if (root.listRevision !== root.archiveRevision) { root.loadPending = true; reloadArchive.restart(); return }
        if (root.loaded && text !== "" && text === root.listedText) { root.loadError = ""; return }
        var data
        try {
          data = JSON.parse(text)
        } catch (e) { root.loadError = "Invalid notification history response."; return }
        if (!Array.isArray(data)) { root.loadError = "Invalid notification history response."; return }
        root.loadError = ""
        data = root.visibleEntries(data)
        var wasLoaded = root.loaded
        root.loaded = true
        if (wasLoaded && !root.differsFrom(data)) { root.listedText = text; return }
        root.entries = data
        root.listedText = text
        root.entriesReset()
      }
    }
  }

  Process {
    id: seenProc
    environment: root.storeEnvironment
    stdout: StdioCollector {
      onStreamFinished: {
        try {
          var data = JSON.parse(text)
          if (data.ok === true) root.lastSeen = Number(data.seen) || 0
        } catch (e) {
        }
      }
    }
  }

  Process { id: markProc; environment: root.storeEnvironment }

  Component.onCompleted: {
    Plugin.ServiceRegistry.instance = root
    readSeen()
    load()
    dndRefresh.restart()
  }

  Component.onDestruction: {
    // A retiring service must not clear its replacement during a reload.
    if (Plugin.ServiceRegistry.instance === root) Plugin.ServiceRegistry.instance = null
  }

  IpcHandler {
    // The panel owns quokecola.omardeck.notifications (open/close); the store needs a distinct target.
    target: "quokecola.omardeck.notifications.store"
    function remove(keysCsv: string): string {
      var keys = keysCsv.split(",")
      if (!Array.isArray(keys) || keys.length > 100 || keys.some(function(key) {
        return typeof key !== "string" || !/^[0-9]+-[0-9]+$/.test(key)
      })) return "error: invalid keys"
      root.removeMany(keys)
      return "ok"
    }
  }

  // Only for testing: it can bring back what was cleared and write fake
  // entries into the archive, which no other program should be able to ask.
  IpcHandler {
    target: "quokecola.omardeck.notifications.test"
    enabled: Quickshell.env("OMARDECK_TEST") === "1"

    // Feed a fake trackpad swipe frame, as bin/edge-swipe would.
    function swipe(kind: string, progress: real, velocity: real): string {
      root.swipe(kind, progress, velocity)
      return "ok"
    }

    function seed(count: int): string {
      Quickshell.execDetached(root.storeCommand(["seed", String(count > 0 ? count : 25)]))
      reloadAfterSeed.restart()
      return "seeding " + count
    }

    function clear(): string {
      root.clearAll()
      return "cleared"
    }

    function reload(): string {
      root.load()
      return "reloading"
    }

    function state(): string {
      return JSON.stringify({
        entries: root.entries.length,
        listLoads: root.listLoadCount,
        focusError: root.focusError,
        loadError: root.loadError,
        newest: root.entries.length > 0 ? root.entries[0].summary : "",
        unread: root.unread,
        hasCriticalUnread: root.hasCriticalUnread,
        watching: watchProc.running,
        loaded: root.loaded,
        lastSeen: root.lastSeen,
        doNotDisturb: root.doNotDisturb,
        dndKnown: root.dndKnown,
        dndBusy: root.dndBusy,
        dndError: root.dndError
      })
    }
  }

  Timer {
    id: reloadAfterSeed
    interval: 600
    onTriggered: root.load()
  }

  // -------------------------------------------------------------- overview
  //
  // The window overview, handed in by the plugin: where it is
  // (hidden|sliding|showing|open), how far up the fingers have pulled it
  // while it opens (0 to 1, or -1 when no swipe is under way), and, as they
  // lift, whether it is opening. Without one nothing here changes.
  property var overview: null
  readonly property string overviewState: overview ? overview.announced : "hidden"
  readonly property real overviewFingers: overview ? overview.upFingers : -1
  readonly property bool overviewShowing: overviewState === "showing" || overviewState === "open"
  readonly property bool overviewOpen: overviewState === "open"
  signal overviewLanding(bool opening)

  Connections {
    target: root.overview
    function onLanding(opening) { root.overviewLanding(opening) }
  }

  // ---------------------------------------------------------------- swipes
  //
  // Two fingers in from the right edge of the trackpad pull the panel open;
  // two fingers to the right push it shut. bin/edge-swipe reads the touchpad
  // and streams the gesture one line per frame; every Panel listens and the
  // one on the focused monitor follows it. Lives here so there is one reader,
  // not one per bar.
  signal swipe(string kind, real progress, real velocity)

  readonly property string swipeScript:
    Qt.resolvedUrl("bin/edge-swipe").toString().replace(/^file:\/\//, "")

  Process {
    id: swipeProc
    command: [root.swipeScript]
    running: true
    stdout: SplitParser {
      onRead: function(line) {
        var f = String(line).split(" ")
        if (f[0] === "arm" || f[0] === "disarm") root.swipe(f[0], 0, 0)
        else if (f[0] === "begin") root.swipe("begin-" + f[1], 0, 0)
        else if (f[0] === "move") root.swipe("move", Number(f[1]), 0)
        else if (f[0] === "end") root.swipe("end", Number(f[1]), Number(f[2]))
      }
    }
    onExited: swipeRestart.restart()
  }

  Timer {
    id: swipeRestart
    interval: 3000
    onTriggered: swipeProc.running = true
  }
}
