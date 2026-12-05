# Omardeck

A window overview, a dock and a notification center for
[Omarchy](https://omarchy.org), made to move together.

![Swiping the overview up, sliding to the next desktop and back, then pulling in the notification center and unfolding a stack](docs/tour.gif)

- **Overview**, from [Aerial](https://github.com/ReidenXerx/omarchy-aerial)
  by ReidenXerx. Swipe up with three fingers and every window on the desktop
  spreads out, live, with your desktops along the top. Swipe sideways to
  slide between desktops, on the bare desktop too. Drop a window on another
  desktop to send it there.
- **Dock.** Pinned and running apps along the bottom of the screen. It hides
  only while a window actually covers it. Click an app with several windows
  and the overview opens on just those; click one whose window is on another
  desktop and the overview slides you there. Drag icons to rearrange them:
  across the divider to pin or unpin an app, or up off the dock to remove it.
- **Notification center**, from
  [Foamy Notification Center](https://github.com/foamrider/foamy-notification-center)
  by foamrider. A sheet that slides in from the right edge, with
  notifications stacked by app, search, history and do not disturb. Swipe in
  with two fingers from the edge of the touchpad to open it.

| | |
|---|---|
| ![A desktop with the dock along the bottom](docs/desktop.webp) | ![The notification center open along the right edge, with notifications stacked by app](docs/notifications.webp) |
| The dock | The notification center |

The three know about each other: the sheet steps aside under your fingers as
you swipe the overview up, the overview keeps its desktop dots above the
dock, and the panels hand over to each other with a slide. With **Frosted
glass** on, the overview's see-through windows, its settings panel and the
notification sheet are all blurred like Hyprland's own windows.

Omardeck builds on two projects, with thanks to their authors:
[Aerial](https://github.com/ReidenXerx/omarchy-aerial) by ReidenXerx and
[Foamy Notification Center](https://github.com/foamrider/foamy-notification-center)
by foamrider. See [Credits](#credits).

## Install

Needs Omarchy with Hyprland's Lua configuration, plus `jq`,
GNU `timeout`, `setpriv`, `inotify-tools`, `file` and ImageMagick 7 (`magick`) for the
notification center.

```sh
omarchy plugin add https://github.com/QuokeCola/omardeck.git
omarchy plugin enable quokecola.omardeck right
```

This puts the bell, and the overview's settings button beside it, at the
right of the bar. If you have Aerial, Foamy Notification Center or the
`quokecola.dock` plugin installed, disable them first: they would register
the same gestures and draw a second dock.

### Optional: swipe the notification center open

The two-finger edge swipe reads the touchpad directly (read-only; scrolling
keeps working), which needs permission to read it:

```sh
sudo cp ~/.config/omarchy/plugins/quokecola.omardeck/extras/70-omardeck-touchpad.rules /etc/udev/rules.d/
sudo udevadm control --reload && sudo udevadm trigger
```

The rule grants the logged-in user access to the touchpad only. Without it,
everything else works and the bell still opens the sheet.

## Remove

```sh
omarchy plugin remove quokecola.omardeck
hyprctl reload
```

Reloading Hyprland drops the gestures and layer rules Omardeck registered
while it ran. A few things it may have written stay until you remove them:

- the shortcuts section between `-- >>> aerial` and `-- <<< aerial` in
  `~/.config/hypr/bindings.lua`, if you saved shortcuts in its settings;
- the dock's settings, `~/.config/omarchy/dock.json`;
- the notification archive, `~/.local/state/omarchy-notification-center`;
- the touchpad rule, if you installed it:
  `sudo rm /etc/udev/rules.d/70-omardeck-touchpad.rules`;
- liquid glass, if you turned it on: Hyprland keeps a loaded plugin until
  you log out, and its builds stay in `~/.cache/omardeck/liquidglass`
  (`rm -r ~/.cache/omardeck`).

## Use

- **Overview:** three fingers up to open, down to close, sideways to change
  desktop. Four fingers up shows every window on every desktop.
- **Settings:** the button beside the bell, dropping down from the bar. Frosted glass, liquid glass, desktop swipes,
  all screens switching together, and keyboard shortcuts (written to their
  own section of `~/.config/hypr/bindings.lua`).
- **Notification center:** click the bell, or swipe in from the right edge.
  Its own settings are under **⋯** in the sheet. More in
  [notifications/README.md](notifications/README.md).

![The overview's settings panel, below the bar](docs/settings.webp)

### All screens together

With this on, every screen switches desktop at once, and workspaces are
numbered in blocks of ten a screen: 1–10 on the laptop, 11–20 on the next
screen to the right, 21–30 on the one after. Desktop 3 is workspace 3 on the
laptop and 13 and 23 on the others.

Screens coming and going keep to that. Unplug one and its windows fold into
the same desktop on a screen that is left (13 on the laptop becomes 3);
plug it back in and the windows folded away from it go back, unless you have
moved them since. Every screen is put on the desktop the laptop shows. This
runs in the shell, so it survives the config reload a monitor profile does on
resume; what was folded is forgotten when the shell restarts.

SUPER + a number slides every screen to that desktop, through any in
between, the way SUPER + CTRL + arrows do; SUPER + SHIFT + a number takes the
window along, and SUPER + SHIFT + ALT + a number sends it there without
following. These replace Omarchy's own number keys while the setting is on;
turning it off reloads the Hyprland config, which puts back whatever was bound
before.

Picking a desktop any other way — the bar's workspace buttons, SUPER + Tab,
a script — brings the other screens along to it too.

### Liquid glass

Off by default. On, whatever Hyprland blurs bends like glass at its edges,
with a thin rim of light: see-through windows, the bar and its panels, the
dock, the notification sheet, and the overview's cards, which draw the same
lens so a window does not change as it becomes a card. It turns Hyprland's
blur down while it is on, since the glass reads best over a nearly sharp
background, and gives yours back when it is off.

It is a Hyprland plugin, in `glass/`, and a Hyprland plugin only loads into
the Hyprland it was built for. So the first time you switch it on, and again
after Hyprland updates, it is built on your machine, which takes a few
seconds and needs `g++`, `make`, `pkg-config` and Hyprland's headers (the
`hyprland` package installs them). Builds are kept in
`~/.cache/omardeck/liquidglass/`, one per Hyprland version. While the switch
is on, the shell loads it at login and after config reloads. How the glass
looks is the plugin's to set: `plugin:liquidglass:refraction`, `bezel`,
`dispersion`, `specular` and the rest, listed in `glass/src/main.cpp`.

### The dock

Configured in `~/.config/omarchy/dock.json`, which the dock watches. Pinning,
unpinning and rearranging icons, from an icon's right-click menu or by
dragging it, writes it for you. See
[extras/dock.example.json](extras/dock.example.json):

| Key | Default | |
|---|---|---|
| `pinned` | `[]` | desktop file ids, without `.desktop` |
| `iconSize` | `38` | icon size in pixels |
| `height` | `63` | dock height in pixels |
| `magnify` | `1.45` | hovered icon scale; `1` turns it off |
| `autohide` | `"smart"` | `"smart"` hides only while a window covers the dock; `"always"`; `"never"` keeps it up and has tiled windows stop above it |
| `slideToWindow` | `true` | the overview slides to a window on another desktop; `false` switches at once |
| `genie` | `true` | minimizing pours the window into its dock icon and restoring pours it back out; minimizing needs `dock/minimize.lua` loaded in Hyprland |
| `hoverWindows` | `true` | resting the pointer on an app with windows open lists them above its icon, to pick one |
| `windowPicker` | `"aerial"` | an app with several windows opens the overview on them; `"cycle"` focuses them in turn |
| `classAliases` | `{}` | `{"<regex on window class>": "<desktop id>"}` for apps whose window class matches no desktop file |
| `uniformIcons` | `true` | draws every icon at the same apparent size, whatever share of its canvas the artwork fills |
| `iconFill` | `0.8` | that size: the side of the square with the area of the artwork's outline (its convex hull), as a share of `iconSize` |
| `iconScale` | `{}` | `{"<desktop id>": <scale>}` sets one app's scale by hand |

The dock measures each icon it shows and keeps the result in `~/.config/omarchy/dock-icons.json`.
It measures again when the shell starts and when the installed apps change, and rewrites the
file if an icon came out different. Deleting the file only makes it measure everything afresh.

## Layout

| Folder | Part | Based on |
|---|---|---|
| `overview/` | the window overview and its settings | Aerial |
| `notifications/` | the notification center | Foamy Notification Center |
| `dock/` | the dock | |

`Service.qml` holds the three parts and hands them to each other;
`BarWidget.qml` is the bar button pair. The READMEs inside `overview/` and
`notifications/` are the original projects' documentation and describe them
as separate plugins.

## Credits

- **Aerial** by DuduPhudu (ReidenXerx),
  <https://github.com/ReidenXerx/omarchy-aerial>, MIT. The overview, the
  gestures and the Hyprland blur port are Aerial's; Omardeck adds to them.
- **Foamy Notification Center** by foamrider, with contributions by Tomas
  Kirkegaard, <https://github.com/foamrider/foamy-notification-center>, MIT.
  It includes Lucide icons (ISC) and code derived from Omarchy (MIT).
- The full history of both is kept in this repository, with their authors.

Omardeck is an independent project. It is not affiliated with or endorsed
by the authors of Aerial or Foamy Notification Center, or by Omarchy.

## License

MIT, see [LICENSE](LICENSE). The code in `overview/` and `notifications/`
stays under its own licenses, listed in [NOTICE](NOTICE).
