# Mandeljulia

**[Try it in the browser](https://josephholten.github.io/mandeljulia/)** (WebGL 2).

This project is based on **MandelJulia by Jan ([@TerenceGitH](https://github.com/TerenceGitH))**:
the idea of exploring the Mandelbrot and Julia sets together as slices of one set in C², the
3D raymarcher and its rendering ideas are his. `MandelJulia.py` is his original program, with
its history; `mj` is a C++ rewrite of it by Joseph Holten.

Renderers for the 4D Mandelbrot/Julia set, the set of pairs (z₀, c) whose orbit under
z ↦ z² + c stays bounded, and for quaternion variants. You view it through 2D and 3D slices.

This repository holds two programs:

- **`MandelJulia.py`**: Jan's original pygame/OpenGL application with a 3D raymarcher, many
  render modes and a settings window. Run it with `python MandelJulia.py` after
  `pip install -r requirements.txt`.
- **`mj`**: a C++ rewrite in progress (SDL3, OpenGL 4.6/4.1, WebGL 2 in the browser). It is driven
  by small JSON state files that are hot-reloaded, and it can render headless. See
  [DESIGN.md](DESIGN.md) for its goals and plan.

## mj

**[docs/TOUR.md](docs/TOUR.md)** shows what mj draws and how to use it, with classic
views (seahorse valley, Julia sets, Tan Lei's similarity, 3D slices) explained.

mj also draws complex functions (`"formula": "surface"`): a parametric surface
u ↦ (z(u), w(u)) in ℂ², typed as expressions such as `gamma(u)` or `1/(u^2+1)`. In 3D it is
projected along the view's fourth axis and drawn as a lit mesh, in 2D as a phase portrait.
`states/function_*.json` are examples, and the tour's
[Complex functions](docs/TOUR.md#complex-functions) section explains them.

Jan's quaternion fractals are formulas too (`"formula": "quaternion_mandelbrot"` or
`"quaternion_julia"`, with the fixed quaternion in `fixed.z0` or `fixed.c`): q ↦ q² + c with
the world point as c or as the start. The tour's
[Jan's quaternions](docs/TOUR.md#jans-quaternions) shows them. Other formulas on the same
two patterns, each with its example in `states/`: higher powers z^n + c (`"power": 3`, on
the complex pair's (z₀, c)), the Burning Ship and the Tricorn (`"formula": "burning_ship"`,
`"tricorn"`, also with any power), and the bicomplex numbers (`"bicomplex_mandelbrot"`,
`"bicomplex_julia"`, mapped as the quaternions), and the Bristorbrot
(`"bristorbrot_mandelbrot"`, `"bristorbrot_julia"`; the fractal is Doug Bristor's,
[bristorbrot.org](https://bristorbrot.org), credited as "Bristorbrot / Doug Bristor,
bristorbrot.org"). See
[Other formulas](docs/TOUR.md#other-formulas). Deep zoom is for the complex pair with power 2
only.

**Windows and macOS users: start with [docs/SETUP.md](docs/SETUP.md)**. It covers
downloading the program, installing a compiler, and building.

**Linux users** can download `mj-linux-x86_64` from the repository's **Releases** on GitHub
and run it without building or installing anything: `chmod +x mj-linux-x86_64`, then
`./mj-linux-x86_64` or `./mj-linux-x86_64 view.json`. It needs glibc 2.35 or newer (Ubuntu
22.04, Debian 12, Fedora 36 and later) and nothing else. `mj-linux-x86_64.tar.gz` adds the
command-line tools, the example states and a menu entry, see
[The Linux release](#the-linux-release).

On Linux you need a C++20 compiler (GCC 11+ or Clang 14+), CMake 3.22+, Ninja and SDL3. On
Arch that is `pacman -S cmake ninja sdl3 yyjson doctest stb glslang`, plus `ffmpeg` for video
and `mpfr` for deep zoom beyond 1e-23 (see below). Libraries that aren't
installed (yyjson, doctest, stb, Dear ImGui, SDL3) are downloaded during configuration, pinned
by hash. So are {fmt} and tl::expected, but only where the standard library lacks
`std::format` (before GCC 13) or `std::expected` (before GCC 12); `-DMJ_FORCE_FALLBACKS=ON`
uses them on any compiler. The configure step prints which of them were found and which were
downloaded. On
Windows the `windows` preset takes all of them from vcpkg (`vcpkg.json`), and the `vcpkg`
preset does the same on Linux or macOS (on Linux, vcpkg's SDL3 build additionally needs
`autoconf autoconf-archive automake libtool` from the system). The Windows release is
cross-compiled on Linux instead, see [Releases](#releases).

```sh
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
./build/dev/mj states/mandelbrot.json
./build/dev/mj states/jan_default.json   # 3D: Jan's startup view
```

The presets are `dev` (debug), `release`, `asan` (address and undefined-behaviour
sanitizers), `ci` (release with warnings as errors), `windows`, `mingw` (the Windows release,
cross-compiled on Linux) and `macos`.
In `dev` a running `mj` switches to the new C++ code after each build, keeping its window
and view ([hot reload](docs/SETUP.md#hot-reload-development)).

Older distributions work too: Ubuntu 22.04 (GCC 11, Clang 14), Debian 12 (GCC 12) and Ubuntu
24.04 (GCC 13) are tested. None of them packages SDL3, so it is built from source, which needs
the X11 and Wayland headers:

```sh
sudo apt install build-essential cmake ninja-build pkg-config libx11-dev libxext-dev \
  libxrandr-dev libxcursor-dev libxi-dev libxss-dev libxfixes-dev libxtst-dev \
  libxkbcommon-dev libwayland-dev wayland-protocols libdecor-0-dev libegl-dev libgl-dev \
  libfmt-dev libstb-dev doctest-dev glslang-tools libgl1-mesa-dri
```

plus `libavcodec-dev libavformat-dev libswscale-dev` for video and `libmpfr-dev` for deep
zoom. The render tests' golden images come from a current Mesa; the llvmpipe of these
distributions (Mesa 22 to 25) differs from them in a few hundred pixels in some scenes, so
configure with `-DMJ_RENDER_GOLDENS=OFF` there: the render tests then skip the goldens and
run everything else. CI builds and tests on all three (job `distros`), and once more with
`-DMJ_FORCE_FALLBACKS=ON` on Arch (job `fallbacks`).

### Keys

Four rules cover them:

1. The left hand moves, the arrows turn.
2. Shift means the 4th dimension.
3. Ctrl with the mouse (a drag, flying or the wheel) is 10× finer; + and − set the speed of the
   keys.
4. A [console](#commands) command is `name=value`, and a name without a value gives the mouse
   wheel to it.

These are the defaults; every key and mouse binding can be changed in the overlay's *settings*
tab or in `settings.json` (see [Settings](#settings)), whose presets include the keys mj had
before (*classic*), and the *help* tab lists the ones in effect. The view's axes are 0 right,
1 up, 2 forward and 3, the hidden fourth.

| Key | 2D | 3D |
| --- | --- | --- |
| W/S | up / down in the picture (axis 1) | forward / back (axis 2); Shift: along axis 3 |
| A/D | left / right (axis 0) | left / right (axis 0) |
| Space/C | out of the picture and back (axis 2); Shift: along axis 3 | up / down (axis 1) |
| Left/Right | turn in plane 02; Shift: plane 03 | the same |
| Up/Down | turn in plane 12; Shift: plane 13 | the same |
| Q/E | roll, plane 01; Shift: plane 23 | the same |
| left drag | pan | orbit (planes 02 and 12; Shift: 03 and 13) |
| right drag | turn the slice (planes 02 and 12; Shift: 03 and 13) | pan |
| middle drag | pan | pan |
| wheel | zoom about the cursor | dolly to the centre |
| double click or tap | that point becomes the centre | the point of the surface there does |

In 3D, M switches between two ways to turn. **Orbit** (the default): every turn, by drag, key or
command, is about the centre of the view. **Fly**: every turn is about the eye, and the mouse
turns the view without a button. Nothing else differs, and a small label shows which it is; see
[Flying](#settings).

| Key | Action |
| --- | --- |
| +/− | speed of moving and turning, by 1.25; the factor shows for a moment |
| M (3D) | fly / orbit |
| R | back to the view in the state file |
| Ctrl+Z | undo: whatever changed the view or its look, by hand or by command; a drag, a held key or a burst of the wheel is one step (up to 100) |
| Enter | a command: the overlay with the cursor in its console |
| \` (backtick), or the *menu* button | overlay on/off (the backtick also while typing in it, and it opens at the console) |
| Tab | the wheel back on the last value a command gave it, again: the next one |
| Esc | back one step: typing, the wheel's value, flying, an open path |
| click or tap (2D) | pick the point for the overlay's *Julia at tap* |
| touch: one finger / two fingers | as the left mouse button / pinch to zoom and pan |
| the *controls* button | on-screen buttons for moving along the four axes, the six rotations and speed (phones) |
| F11 | fullscreen |
| Ctrl+O | open a state, path or PNG (a file dialog; also the overlay's *open* button) |
| Ctrl+S / Ctrl+R | save to / reload from the state file |
| F12 | screenshot next to the state file (2×2 supersampled), carrying its state |
| Shift+F12 | open the overlay's *export image*; pressed again there, start the export |
| K | append the view as a keyframe to `<state>.path.json` (or to the open path) |
| P | play / pause / resume that path; `mj anim.path.json` or dropping one opens it |
| with a path open: R, `,` / `.`, Esc | restart; step 1 s back / forward (Shift: one frame); leave |

Opening or dropping a `.json` makes it the state file; a PNG from F12 or `mjrender` restores
the view it shows, and so does `mj view.png`, while the state file stays where it was (so
Ctrl+S writes that view into it). A `.json` without a `frame` is a look (see
[Looks and saved views](#looks-and-saved-views)): opening or dropping it applies it onto the
view shown, and the state file stays. The example states of `states/` and the tour are built
into every binary: the overlay's *examples* menu shows one, and `mj`, `mjrender` and
`mjmesh` take a name where no file of that name exists (`mj deep_spiral`,
`mjrender tour/seahorse`; `mjstate --list` lists them). Errors and warnings appear in the
overlay and on stderr.

Depth of field, the autofocus lock, approach, upright and carrying the light have commands
(below) and no default keys; the *settings* tab can give them some.

### Commands

Enter opens the console. Every command is `name=value`, several on a line are separated by `;`,
Tab completes and Up/Down walk the history. A line is one step for Ctrl+Z.

`help` lists the commands and goes deeper from there: `help center` explains one command,
`help set` lists the groups of settings, `help set raymarch` a group's settings with their values,
ranges and what each does to the picture, `help set raymarch.march` (or `help march`) one setting
in full with its choices, and `help shadow` everything that mentions a word. The lines of these
lists can be clicked or tapped: a group opens, a setting takes the mouse wheel, a choice is set. A
name in yellow with a `*` differs from the default, and a dimmed line has no effect in the present
view, with what it needs.

| Command | |
| --- | --- |
| `center c=-0.7436+0.1318i scale=1e-6` | puts that point in the middle, without turning; what is left out stays. `+=` and `-=` move it. Every digit typed counts, however deep the zoom |
| `eye z0=0 c=-2` | 3D: the same, placing the camera; `scale` then moves the centre along the view |
| `look c=1`, `look c=-i` | faces a direction; what is left out is 0 |
| `look c=1 up=z0.im hidden=c.im` | also says where up and the hidden axis point: an axis, `up=-c.re`, or components, `up.z0=1+i up.c=2`. They need not be perpendicular; left out, they are what facing an axis always gave (up is Im z₀ where that is possible) |
| `look at c=-0.75` | 3D: turns to a point, the eye staying; it becomes the centre, and what is left out is the present centre's |
| `turn yaw=90 pitch=-5 roll=10` | exact degrees, in the order written: yaw right (plane 02), pitch up (12), roll as E (01), and with Shift's planes `yaw4` (03), `pitch4` (13), `roll4` (23) |
| `mandelbrot`, `julia c=-0.8+0.156i` | the flat pictures: the whole Mandelbrot set, and the filled Julia set of that c, or without one of the c at the view's centre. Only the view changes. For the Burning Ship and the Tricorn they are that formula's; the other formulas have none |
| `cut`, `cut depth=0.7` | 3D: opens the set with a cut that faces you and moves with the camera, the wheel on its depth (0 at the camera, 1 through the centre) |
| `cut z0.im=0`, `cut z0.im` | 3D: a cut that stays at that coordinate, and the view turns to face it; the half beyond it stays. `+=` and `-=` move it, and without a value the wheel does, from where the cut is or from the centre |
| `cut mandelbrot` | the Mandelbrot set as the cut face of the 3D shape, from any view; `set surface.color_mode=period` makes it stand out |
| `cut flip`, `cut off` | keeps the other half, the view staying; no cut. `set divider.normal=[...]` makes a cut in any direction |
| `where` | the view as commands that bring it back, also in the clipboard |
| `undo` | as Ctrl+Z |
| `set fov=70`, `set fov+=5` | any field, as `mjrender --set` takes it; `+=`, `-=`, `*=`, `/=` for numbers. `fov` is short for `raymarch.fov`; an ambiguous short name lists what it may mean. `palette` alone is `surface.palette` in 3D (`set palette=fire`); in 2D it is the group `palette.frequency`, `palette.phase` |
| `set raymarch`, `set` | lists a group, or all of them, as `help set` does |
| `get [KEY]`, `reset KEY`, `reset all` | a field or all that are not default; the defaults |
| `set speed.move=2`, `set speed.turn=0.3`, `reset speed` | the speeds of the keys, in view heights and radians per second (0.01 to 20 and 0.05 to 4). They are settings of mj, not of the view |
| `approach`, `upright` `[on\|off]` | the [navigation aids](#settings) |
| `light`, `light carry` | puts the light 1.5 in front of the eye; carries it there until the same again (3D) |
| `focus`, `focus lock` | depth of field, focused on what the autofocus point shows, the centre unless picked (the overlay's *auto* by the focus slider); the autofocus lock (`lens.autofocus`, Jan's autofocus): the focus follows the view (the overlay's *lock*; *pick point*, then a click, moves the point) |
| `save`, `png`, `mesh`, `export`, `export video` | see [Overlay](#overlay) |

The names of the coordinates are the formula's: `z0` and `c`, complex (`-0.7436+0.1318i`, `i`,
`1e-3-2e-5i`), or their parts `z0.re z0.im c.re c.im`, for the complex pair, the Burning Ship
and the Tricorn; `x y z w` for the quaternion, bicomplex and bristorbrot formulas; `z` and `w`,
complex, for the graphs of functions.

**Dials.** A name without a value, such as `set fov`, `center c.im`, `center scale`,
`turn yaw4` or `cut z0.im`, gives the mouse wheel to it: a label shows the name and value, the wheel changes it
(Ctrl: 10× finer), and Esc, or a click on the label, gives the wheel back. This holds in every
preset of the bindings, whatever the plain wheel does there; what is bound to the wheel with a
key or button held, such as Jan's middle button, stays. A step is a hundredth of the range that is
useful for the field (its limits may be far wider) or, for ranges over many decades, 10% of the
value; a position moves by a fraction of the view, an angle by 2°, and names and switches step
through their values. The console prints a number's range, or the list of the choices with the
present one marked; the mark follows the wheel.

### Overlay

One panel: along the right edge of a landscape window (drag its left edge to widen it), a
drop-down from the top on a portrait one such as a phone (drag its bottom edge). Above its
tabs are the state file, errors, the open, save and screenshot buttons (on the web: open,
copy a link and download the state, download a PNG), the examples menu and the look menu.

- *quick*: 2D/3D; in 2D, the Julia set of the c at the view's centre or at the last click or
  tap, and back to the Mandelbrot set; the offsets out of the slice (what Space/C and
  Shift change); buttons for rotations by a step and R; *saved views* (below); the
  common look settings; the cut (divider and section mode, below); *export mesh* (3D, below);
  *export image*; *export video* (not on the web); status.
  The status shows the frame time, the resolution the view is drawn at and the samples
  averaged so far. A moving view is drawn with fewer pixels to keep near 30 frames a second;
  at rest the resolution climbs back to 100% and up to 64 samples refine it. A slow view gets
  there too, only later: a sample may take half as long as the view has rested so far, and one
  that takes longer than a frame is drawn a band of rows per frame (`samples 3 + 40%`), so the
  keys and the overlay keep responding.
- *fields*: every field of the state, generated from its description, with a filter. Fields
  that differ from the defaults are highlighted; the tooltip of a name says what it does; a right
  click resets one or copies it as a console command.
- *console*: the [commands](#commands), also `set KEY VALUE`, `save`, `png`,
  `mesh [N] [stl|ply] [Nms]`, `mesh cancel`, `export [WxH] [ssN] [fit|fill] [jan]`,
  `export video [...]` (below), `export cancel`, `export video cancel`, `clear` and
  `help`. Above the input is the log of errors, warnings and messages, which a right click copies;
  the tab counts new problems.
- *settings*: key and mouse bindings, presets, mouse sensitivity, speeds; see [Settings](#settings).
- *help*: the keys, the fields that differ from the defaults, credits and licences.

**Section mode** (3D): flying into the solid turns the screen one colour, since every ray
starts inside the set. The command `cut`, or the overlay's *section* checkbox (`divider.follow_camera`), attaches
Jan's divider to the camera at `divider.depth` times the distance to the point looked at
(1: through it), so the screen shows a cross-section; `divider.face = flat` lights the cut
face as a plane, and *period colours* colours it by the period of the attracting cycle.

### Looks and saved views

A **look** is a state file without a `frame`: it changes the fields it names and keeps the
rest, the view above all. `looks/` holds Jan's six material presets (Chrome, Gold, Brushed
metal, Colored titanium, Frosted glass, Clear dielectric), built in like the examples: the
overlay's *look* menu applies one onto the view shown, and *look from file* takes the look of
any state file or PNG, i.e. all but its `slice` and `frame`. A look is an unsaved edit like any
other, so Ctrl+S writes it into the state file. `mjstate --looks` lists the built-in looks,
`mjstate gold` prints one. As in Jan's program, a preset's colour (`surface.mono_color`)
shows in the *monochrome* colour mode and tints glass; with the palette, metals reflect in
the palette's colours.

**Saved views** (Jan's viewpoint bookmarks) are in the quick tab: *save view as* keeps the view
and its look under a name. For a saved view, *go to* (or a double click) takes only its slice
and frame and keeps the look, *apply look* takes everything else and keeps the view (Jan's
"apply settings only"), *load all* both (Jan's "teleport"); *rename* and *delete*. Each one is
an ordinary state file, `views/NAME.json` next to `settings.json` (see [Settings](#settings);
`~/.config/mj/views/` on Linux), which `mj`, `mjrender` and `mjmesh` open like any other. On
the web they are kept in the browser's local storage (`mj.views`). *save to file* writes the
view to a state file chosen in a dialog, and the state file stays the one it is (on the web,
Ctrl+S downloads it).

### Orientation axes

In 3D the bottom left corner shows how the view lies in ℝ⁴: the four world axes as they point on
the screen, named as in the commands' coordinates (Re z0, Im z0, Re c, Im c, or x, y, z, w) and
turning with the view. An axis is shorter the more it points at or away from you, or leans into
the direction the slice leaves out. One along the view direction is a ring, with a dot where it
points at you and a cross where it points away; one left out of the slice is named instead,
`hidden: Im c`. The last line is the direction you look in: `facing +Re c`, or the nearest axis
and the angle to it, `facing +Re c, 23° off`.

They ignore the mouse and are not in screenshots, exported images or videos. The *orientation
axes* checkbox in the *settings* tab (`"axes": false` in `settings.json`) turns them off. They
move up above the on-screen controls and are left out where a small window has no room.

### Settings

mj keeps its own settings, apart from the state files: key and mouse bindings, mouse
sensitivity, inverted flying, the speeds of moving and turning, the navigation aids (below), whether the
overlay shows at start, the [orientation axes](#orientation-axes), and optionally a state to start with (`"start": "tour/seahorse"`, used when mj is started
without a file). The overlay's *settings* tab edits them and saves every change; it shows the
file it uses and offers *reset all*. Nothing is written until something is changed, and the
command-line tools (`mjrender`, `mjmesh`, `mjstate`, `mjbench`) never read it.

The file is the first of:

1. `mj --settings FILE`, then the `MJ_SETTINGS` environment variable;
2. `settings.json` next to the executable, if it exists: a portable install, e.g. on a USB
   stick (create an empty `{}` there to switch to it);
3. the per-user file: `$XDG_CONFIG_HOME/mj/settings.json` (by default
   `~/.config/mj/settings.json`) on Linux and BSD, `%APPDATA%\mj\settings.json` on Windows,
   `~/Library/Application Support/mj/settings.json` on macOS.

The working directory is never searched. On the web, the settings live in the browser's
local storage (`mj.settings`). An unknown key in the file is reported and ignored; a broken
file is reported, mj runs with the defaults, and the file is left alone until the *settings*
tab is told to replace it. Any field but `layout` may be left out:

```json
{
  "layout": 2,
  "keys": {
    "autofocus": ["F"],
    "mouse_look": ["M", "Ctrl+L"],
    "screenshot": ["F12", "Shift+P"]
  },
  "mouse": {
    "sensitivity": 0.7,
    "invert_y": false,
    "buttons": { "roll": ["Ctrl+Left"], "zoom_to_mouse": ["Ctrl+Wheel"] }
  },
  "move_speed": 0.5,
  "turn_speed": 1.0,
  "navigation": { "approach": false, "upright": false },
  "overlay": true,
  "axes": true,
  "start": "jan_default"
}
```

`layout` says which defaults the bindings were written against. A file without it is from before
the present controls: bindings that were still the old defaults become the new ones, those you
had changed stay (a new default gives way where it would share their key), and a file that held
the Jan, Minecraft or ParaView preset keeps it whole. mj says so once and writes `layout` when it
next saves.

Keys are written as SDL names them (`"Space"`, `"Return"`, `"Keypad +"`, `"Left Shift"`,
`"F1"`, letters and symbols as themselves), with modifiers `Ctrl`, `Shift`, `Alt` and `GUI`
(also `Cmd`, `Super`) in front: `"Ctrl+O"`, `"Shift+1"`. A press fires the bindings whose
modifiers are all held, and of those only the ones naming the most: with `R` and `Ctrl+R`
bound, Ctrl+R only reloads, while Shift+R still resets. Movement, turning and the light work
by physical key, so W/A/S/D stay in place on AZERTY and QWERTZ keyboards; a bare modifier such
as `"Left Shift"` can be bound to them. The *help* tab and the *settings* tab list the action
names; in the *settings* tab a click on a key rebinds it (press the new one; Esc cancels), a
right click removes it, and *add* adds another. A key already in use elsewhere is flagged,
with the choice of removing it there or keeping both.

Mouse bindings map a button (`Left`, `Middle`, `Right`, `X1`, `X2`, or `Wheel`) with
modifiers, and possibly one other button held (`"Middle+Wheel"`), to a manipulator: `orbit` (2D:
pan), `tilt` (2D: turn the slice, 3D: pan), `pan`, `roll` (around the view axis, following the
pointer's angle about the window's centre), `zoom` (drag up, or the wheel: dolly towards the
centre), `zoom_to_mouse` (towards the point under the cursor), `rotate_4d_y` and `rotate_4d_x`
(the wheel, or a drag, rotates in the planes 13 and 03, out of the 3D slice into the fourth
axis), `look` (a click starts flying; 2D: pan) and `light` (held: carry the light; double click:
leave it 1.5 in front of the eye). Ctrl makes a drag or the wheel 10× finer unless its binding
names Ctrl. Shift+wheel arrives as a sideways wheel on macOS and is taken as the wheel there.
Browsers deliver touchpad pinching as Ctrl+wheel; it zooms at the normal rate.

**Flying** (3D; M by default, or a `look` button): the pointer disappears, and moving the
mouse turns the view about the eye, 0.003 radians per point times the sensitivity, as in Jan's
MandelJulia.py. Everything else is as when orbiting, except that all turns are about the eye. Esc
or M leaves it, so does switching to 2D. Neither way changes the picture: back to orbiting, the
centre moves onto the surface in the middle of the screen, if there is one, with the eye where it
was. (Only fog, which starts at the centre, changes; and the projections other than perspective
and curvilinear, whose picture depends on the centre's distance, leave it alone.) On the web it
uses pointer lock; when the browser ends it (Esc, switching tabs), mj stops flying too.

The *settings* tab's **presets** replace the key and mouse bindings and keep the rest:

- **mj**: the bindings in [Keys](#keys), the default.
- **classic**: mj's bindings before these, which the next three build on. W/S move along axis 2
  and E/Q along axis 3, in 2D too, Space/C along axis 1; 1–6 rotate by a step in the planes 01
  02 03 12 13 23 (Shift: back); F1–F4 face +x, +y, +z, +w, held together the diagonal (Shift:
  against the axis); right, middle and Shift+drag pan; Shift+wheel and Alt+wheel rotate in the
  planes 13 and 03; F and Shift+F are `focus` and `focus lock`, G approach, U upright, L held
  carries the light; Tab and Enter show the overlay. There is no key into the 4th dimension for
  turning.
- **Jan**: MandelJulia.py's mouse. A left click starts flying; the wheel rotates in plane
  13, with the middle button held in plane 03; the right button held carries the light, a
  double right click leaves it in front of the eye. No orbit, pan or zoom by mouse.
- **Minecraft**: Shift (left) moves down instead of C, and Shift does nothing else with the
  mouse: a left click starts flying, the right button orbits, the middle one pans,
  Alt+wheel and middle+wheel rotate into the fourth axis. Shift+1–6 and Shift+`,`/`.` still
  rotate back and step frames, and move down while held.
- **ParaView**: ParaView's default 3D camera mouse (its `Camera3DManipulators`, from
  `Remoting/Views/Resources/views_remotingviews.xml` in ParaView's sources): left rotates,
  middle pans, right zooms; Shift+left rolls, Shift+middle rotates; Ctrl+left zooms,
  Ctrl+middle rotates, Ctrl+right zooms to the mouse; the wheel zooms, Ctrl+wheel to the
  mouse. ParaView's Shift+right (skybox rotation) has no counterpart and zooms.
  Shift+wheel and Alt+wheel rotate into the fourth axis as in *classic*.

**Navigation aids** (3D; the *settings* tab's *navigation*, or the commands `approach` and
`upright`; both off by default, as
in MandelJulia.py):

- **approach** (`navigation.approach`): a movement stops just before the set instead of
  flying into it, as Jan's Shift+movement does; in mj it is a switch, so Shift stays free for
  bindings. Each frame a move key is held, mj marches one ray from the eye along the
  movement, on the CPU at the view's full iterations (well under a millisecond), and stops
  max(2 `raymarch.step`, 0.001 × distance) short of the first point of the set. The floor and
  the light are no obstacles, a view whose eye is already inside the set moves freely, and
  the wheel's dolly (and zoom to the mouse) stops the same way. The overlay says
  "approach: stopped before the set" while it holds the view back.
- **upright** (`navigation.upright`, Jan's world-up lock): world +y (Im z₀, Jan's Y) stays
  up. Turns in the planes 02 and 12 are about world up and stop 1°
  short of straight up or down; W/S stay level and Space/C go straight up and down; the view
  never rolls, so Q/E do nothing. Switching it on straightens
  the view. Rotations into the fourth axis (with Shift) keep working: each is
  followed by the roll that puts up back up, which leaves the slice as the rotation chose it
  (Jan's lock undoes them instead).

### Deep zoom

In the 2D slice of z² + c, keep zooming: below a scale of 1e-3 mj iterates in pairs of
floats (about 44 bits; the web build has no such path and goes straight on to perturbation),
and below 1e-9 it switches to perturbation (the other formulas stay in fp32). A reference orbit at the view's centre is computed in high
precision on a background thread, and the GPU iterates each pixel as a small offset from
it. The overlay's status section
shows the mode in one line, e.g. `precision: perturbation, ref 3605 it, 1.2 ms`, and below
it the arithmetic (double, double-double or MPFR with its bits) or the progress of a new
reference. While a new reference is computed, the previous one keeps drawing.

```sh
./build/dev/mj states/deep_seahorse.json       # a minibrot at 5e-21
./build/dev/mj states/deep_spiral.json         # a Misiurewicz spiral at 1e-100 (MPFR)
./build/dev/mj states/deep_julia_spiral.json   # the Julia set at the same point, 1e-20
./build/dev/mjrender --path paths/deep_zoom.path.json --size 1280x720 --video deep.mp4
```

The view's origin is stored as exact decimal strings, as many digits as the depth needs, so
state files, PNG metadata and paths keep deep views exactly. `"precision"` in a state file
is `"auto"` (the default), `"float"` (fp32 only), `"double"` (pairs of floats; perturbation
where the GPU lacks them) or `"perturbation"` (always, in 2D).
`"bla": false` turns off the bilinear approximation, which skips the iterations where the
offsets stay linear (about 3× faster at 1e-50, 6× at 1e-100); it is on by default.

Depth limits: with MPFR (and in the web build), a scale of about 1e-300 (the scale is a
double). Without MPFR, reference orbits are computed in double-double, which is enough down
to about 1e-23. Deeper views still render, but the reference point is rounded to about 32
digits: first the picture shows a nearby place instead of the one in the coordinates, and
from around 1e-32 on an unrelated one. The overlay, `mjrender` and `mjbench` say so.
CMake uses MPFR when it finds it (`-DMJ_MPFR=AUTO`, the default; `ON` requires it, `OFF`
leaves it out). The released Windows exe has it; the `windows` preset builds it with vcpkg
when asked to (`-DVCPKG_MANIFEST_FEATURES=deepzoom`); on macOS, `brew install mpfr`.

Deep views with many iterations are slow: the minibrot above needs 30000 iterations and
takes about 0.9 s per 1080p frame on a Radeon 780M.

### Headless rendering

`mjrender` renders without a window. On Linux it uses EGL and needs no display server, so it
works over SSH and in CI:

```sh
./build/dev/mjrender --size 3840x2160 --ss 3 --out-dir renders states/*.json
./build/dev/mjrender -o big.png --size 7680x4320 some-screenshot.png   # re-render a view
```

Images of any size are drawn in tiles and compressed into the PNG as the rows come, so
neither the GPU nor memory limits them (bloom excepted: it blurs the whole image and is left
out, with a note on stderr, above 50 megapixels drawn, supersampling included).

### Image export

The overlay's *export image* (*quick* tab; Shift+F12 opens it, and starts the export when it
is open) renders the view as a large PNG next to the state file, named as F12's screenshots,
while the viewer keeps running: a few milliseconds of each frame go to it, the section shows
its progress, and *cancel* (or a code reload) drops it with its half-written file. By
default it makes Jan's 8000×6000 at 2×2 samples per pixel; the size can be set in pixels or
as a scale of the window (presets: the window ×1, ×2, ×4, 4K, 8000×6000). An image of
another shape than the window either *fits* (all of the view, more of the scene beside or
above it; Jan's screenshot does this) or *fills* (the middle of the view, cropped). *quality*
overrides, for the export only, the iterations and in 3D the march steps, step and shadow
steps; *Jan's screenshot quality* sets his 5000, 5000, 0.0005 and 1000. The PNG carries the
view's state as F12's does, without the export's size or quality. While it runs, the view
stops refining after its first sample. On the web the PNG is downloaded, up to 48 megapixels
(8000×6000) and 16384 pixels per side; natively up to 1000 megapixels and 32768 per side.

`mjstate` prints the state a PNG carries as JSON, or writes it to a file that the tools
open like any state file; it does the same for a built-in example or look:

```sh
./build/dev/mjstate some-screenshot.png -o view.json
./build/dev/mjstate --list
./build/dev/mjstate --looks
```

### Animations and video

A path file lists keyframes: views built on each other with relative `rotate`, `move` and
`zoom` steps or any state fields (format in `src/core/path.hpp`, examples in `paths/`).
Press K in the viewer to collect keys, P to preview them, then render:

```sh
./build/dev/mjrender --path paths/mandelbrot_to_julia.path.json --video m2j.mp4
./build/dev/mjrender --path paths/jan_turntable.path.json --size 1280x720 --shutter 4 \
    --codec av1 --out-dir frames --video turntable.webm   # frames/ makes it resumable
```

`--video` needs FFmpeg's libraries at build time (`pacman -S ffmpeg`, `brew install ffmpeg`);
such a build uses the encoders the system's FFmpeg has, x264 first. The releases have an
LGPL-only FFmpeg built in, without x264 and x265, so H.264 and HEVC come from the operating
system or the graphics driver. The first encoder that works wins:

| | `--codec h264` (default), `hevc` | `--codec av1` |
|---|---|---|
| Windows exe | Media Foundation, NVENC, AMF | SVT-AV1 (software) |
| Linux release | VAAPI (Intel, AMD), NVENC | SVT-AV1 (software) |

Without a GPU encoder, `--codec av1` still works. `--encoder` names one instead, e.g.
`av1_vaapi`, `av1_nvenc` or `av1_mf` for AV1 on the GPU. VAAPI takes the first GPU it has a
driver for; `MJ_VAAPI_DEVICE=/dev/dri/renderD129` picks another. The `windows` preset builds
an FFmpeg like the Windows exe's with vcpkg when asked to (`-DVCPKG_MANIFEST_FEATURES=video`).
Without the libraries, `--out-dir` still writes PNG frames.

**In the viewer**, the overlay's *export video* (*quick* tab, below *export image*) renders the
path into a video while the viewer keeps running; its frames are those `mjrender --path` draws
with the same settings, bit for bit. The path is the one open (`mj anim.path.json`, P), or else
the keys K recorded into `<state>.path.json`; the section shows its duration and frame count.
It has the size (the window, the window ×2, 720p, 1080p, 4K or any), the frame rate (the
path's, 24, 30 or 60), supersampling, motion blur (`--shutter`), the quality overrides of the
image export, the codec (h264, hevc, av1; the encoder is the first that opens, as above, or
one named under *encoder*) and the container (.mp4, .mkv, .webm, .mov). The file goes next to
the state file, dated as F12's screenshots. A few milliseconds of each frame draw a part of a
video frame; finished frames go to the encoder on a thread of its own, and a deep path's
reference orbits are computed on another, so the window keeps its frame rate (with
`MJ_FRAME_LOG=1`: 16.7 ms median and 21.7 ms at most on a Radeon 780M, for a deep 640×360 zoom
to 1e-30). The section shows the frame, the time left and the encoder; *cancel*, a failure or
a code reload stops it and removes the partial file. The console's `export video` takes the
settings as words: a size (`1280x720`, `720p`, `1080p`, `4k`, `window`, `x2`), a frame rate
(`24`, `30`, `60`, `path`), `ssN`, `shutterN`, `h264`/`hevc`/`av1`, `mp4`/`mkv`/`webm`/`mov`,
`encoder=NAME` (or `auto`), `frames` (PNG frames instead) and `jan` (Jan's screenshot
quality), e.g. `export video 1080p 60 av1 webm`. The action `export_video` (no key by default;
bind one in the *settings* tab) opens the section, and starts the export when it is open. A
build without FFmpeg writes numbered PNG frames, carrying their states, into a dated folder
instead, as `--out-dir` does; with FFmpeg that is the section's *PNG frames*.

### 3D printing

`mjmesh` turns the 3D slice of a state into a watertight mesh. The GPU evaluates the
distance estimate on a voxel grid, the CPU fills enclosed cavities and drops loose pieces,
and marching cubes writes binary STL or PLY (with colours), in millimetres:

```sh
./build/release/mjmesh states/jan_default.json --resolution 512 --size-mm 120 -o jan.stl
./build/release/mjmesh view.json --thicken 0.5mm --close 1 -o view.stl -o view.ply
```

Every run reports whether the mesh is watertight, manifold and oriented, and its volume.

The viewer does the same from the overlay (*quick*, *export mesh*, or the console's `mesh`),
with mjmesh's defaults and a choice of resolution, thickening, cavity filling and format. The
file goes next to the state file, or on the web is downloaded (192³ by default there, up to
1024³). The view keeps moving while it runs: the export works a few milliseconds per frame,
and the overlay shows its stage and progress with a button to cancel. jan_default takes
0.9 s at 256³ and 43 s at 1024³ in Chrome on a laptop's integrated GPU, at 60 frames per
second throughout.

### Benchmarks

`mjbench` times scenes on the GPU (median of 10 frames, `GL_TIME_ELAPSED`) and reports the
work behind each frame (march steps per ray, iterations per pixel). `--set` changes a field
in every scene, which is how the behaviour flags were compared
([docs/flags.md](docs/flags.md)):

```sh
./build/release/mjbench bench/*.json
./build/release/mjbench --set raymarch.normal=escape bench/3d_*.json
./build/release/mjbench --against 10 bench/2d_seahorse.json   # pixels that 10x iterations change
./build/release/mjbench --adapt --against 10 bench/2d_*.json  # adaptive iterations against fixed
```

`"iterations_mode": "adaptive"` in a 2D state of z² + c lets the viewer choose `iterations`
from what the view shows, raising it as you zoom (and the frame time with it); the default
`"fixed"` keeps the state's count. The count the viewer arrives at is saved with the state, so
mjrender renders the same image. See [docs/flags.md](docs/flags.md) for why it is not the default.

`mjrender` takes the same `--set` options. In the viewer, `MJ_FRAME_LOG=1 ./build/dev/mj`
(on the web `?frame_log=1`, in the browser console) logs every frame: its time, the seconds
since the view last changed, the resolution and the samples.

Jan's colouring options for the 3D view (see DESIGN.md, "Jan's look"), e.g. his reference
look:

```sh
./build/release/mjrender --set surface.smooth=true --set camera.exposure=0.5 states/jan_default.json
./build/release/mjrender --set surface.palette=ice --set camera.tone_mapping=aces states/jan_default.json
./build/release/mjrender --set raymarch.march=distance --set raymarch.escape_radius=parameter states/jan_look.json
```

and his materials, floor, cutaway, lens, ghost mode and ghost-ray overlay:

```sh
./build/release/mjrender --set material.mode=metallic --set floor.enabled=true --set floor.mode=mirror states/jan_look.json
./build/release/mjrender --set divider.enabled=true --set 'divider.normal=[0,1,0,0]' states/jan_look.json
./build/release/mjrender --set divider.enabled=true --set divider.follow_camera=true --set divider.face=flat --set frame.scale=0.25 states/jan_distance.json
./build/release/mjrender --set lens.depth_of_field=true --set lens.focus_distance=2 --set lens.chromatic_aberration=0.004 states/jan_look.json
./build/release/mjrender --set lens.projection=curvilinear --set surface.color_mode=ghost states/jan_default.json
./build/release/mjrender --set ghost_rays.enabled=true --set ghost_rays.count=4 states/jan_look.json
```

Colourings that show the mathematics (DESIGN.md, "Colourings"): the period of the attracting
cycle of z² + c (also the interior of a 2D slice), orbit traps, and grid lines of c (the
Julia sets the slice is stacked from) or z₀ on the surface:

```sh
./build/release/mjrender --set surface.color_mode=period --set surface.lines.enabled=true states/jan_distance.json
./build/release/mjrender --set surface.color_mode=trap --set surface.trap.shape=circle states/jan_look.json
```

and lighting beyond his (DESIGN.md, "Lighting"): ambient occlusion, soft shadows and global
illumination, which the viewer accumulates while the view rests:

```sh
./build/release/mjrender --set lighting.ao=true --set lighting.soft_shadows=true --set lighting.gi=true states/jan_distance.json
./build/release/mjrender states/jan_lit.json   # all three, 32 bounces per pixel
```

and an atmosphere of mj's own: a glow where rays pass close to the set, depth fog and bloom
(`states/jan_atmosphere.json` has all three):

```sh
./build/release/mjrender --set atmosphere.glow=true --set atmosphere.fog=true --set atmosphere.bloom=true states/jan_distance.json
```

### Tests

`ctest` runs the unit tests and, when the tools are installed, the shader validation
(glslangValidator) and the GPU render tests (Linux, on Mesa's llvmpipe). The render tests
compare every pixel's escape value with a double-precision CPU implementation and each scene
in `tests/render/scenes/` with its golden image. After an intended visual change:
`MJ_UPDATE_GOLDENS=1 ctest --preset dev -R render`, then look at the new goldens before
committing them.

### Web

The same viewer runs in the browser on WebGL 2, built with Emscripten (`pacman -S
emscripten`; building GMP and MPFR for it also needs `m4`, `make` and a native C compiler):

```sh
emcmake cmake --preset web && cmake --build --preset web
python -m http.server -d build/web 8000   # then open http://localhost:8000/mj.html
```

`?state=NAME` and `?path=NAME` open `states/NAME.json` and `paths/NAME.path.json`, which are
packed into `mj.data`. Ctrl+S (or the overlay's button) puts the view into the URL as a
link, copies it, and downloads the state file; F12 or the button downloads a PNG. Dropping a
state, path or PNG onto the page, or choosing one with Ctrl+O or the *open* button, opens it. *Export mesh* downloads an STL or PLY of the 3D
slice. There is no video export in the browser: it has no FFmpeg and the page no threads; the
browser's own encoders (WebCodecs) could do it one day. Every field is reachable there through the overlay's *fields* and *console* tabs. On
phones the overlay starts hidden and drops down from the top; touch gestures, the *controls*
pad and the overlay's buttons stand in for mouse and keys.

Deep zoom goes as deep as natively, to about 1e-300. Beyond 1e-23 the reference orbit
comes from GMP and MPFR compiled to WebAssembly, in a separate module (`mj_reference.js` and
`.wasm`, 0.5 MB) that runs in a Web Worker, so the page stays responsive while it computes.
The page fetches it only once a view is deeper than about 1e-18, so the first load is
unchanged. The first build compiles GMP and MPFR from source (pinned versions, a few
minutes; `cmake/WebMpfr.cmake`), later builds reuse them. If the worker cannot be loaded,
deep zoom stops at 1e-23 as before. Every push to `main` deploys the build to GitHub Pages
(`.github/workflows/pages.yml`), which caches GMP and MPFR between runs.

### Releases

`mj` is a single self-contained file: the shaders, licence texts and example states are
compiled in (the Windows zip and the Linux tarball also have the texts as files, for
`mjrender`, `mjmesh` and `mjstate`). In
development builds it reads the shaders from `shaders/` instead, so edits there are
hot-reloaded. A packaged build can be edited the same way with
`mj --export-shaders DIR` and then `mj --shaders DIR`.

CI builds `mj-windows-x64.exe` and `mj-linux-x86_64` on every push: under *Actions*, the run's
page has them as the artifacts `mj-windows-x64` and `mj-linux-x86_64` (for 30 days, and only
when signed in to GitHub). They are uploaded before the tests run, so a red run has them too, as
long as they compiled. When a `v*` tag is pushed, both are attached to a GitHub release, together
with a zip of the Windows build and a tarball of the Linux build, which also hold the
command-line tools and the example states:

```sh
git tag v0.1.0 && git push origin v0.1.0
```

The Windows exe is cross-compiled on Linux with MinGW-w64 (`.github/workflows/ci.yml`, job
`windows-mingw`), fully static, with the same features as the Linux build: MPFR for deep
zoom, and FFmpeg for `--video`. Before a release it also has to pass `windows-smoke`, which
runs it on a Windows runner without building anything there: the unit tests, `mjrender`
images of a 2D, a 3D and a deep view compared with the Linux build's (within a tolerance;
`.github/scripts/compare_images.py`), a short AV1 video, and `mj` itself started, screenshot
and closed. The runners have no GPU, so Mesa's software renderer
([mesa-dist-win](https://github.com/pal1000/mesa-dist-win)) is put next to the exes as
`opengl32.dll`; the images and the screenshot are the job's artifacts. The `windows` job
builds natively with Visual Studio and vcpkg, as [docs/SETUP.md](docs/SETUP.md) describes,
without MPFR and FFmpeg.

#### The Windows exe, built on Linux

Needs `pacman -S mingw-w64-gcc nasm` (and `wine` for the tests). The dependencies (SDL3,
GMP, MPFR, SVT-AV1 and FFmpeg, versions and hashes in `cmake/mingw/build-deps.sh`) are built
once into `build/mingw-deps` (about seven minutes on two cores; `CMAKE_BUILD_PARALLEL_LEVEL`
sets how many it uses, all by default), and mj then in a minute and a half:

```sh
cmake/mingw/build-deps.sh
cmake --preset mingw
cmake --build --preset mingw
ctest --preset mingw                     # under wine
cmake --install build/mingw --component app --prefix mj-windows-x64 --strip
```

`mj-windows-x64/` then holds what the release zip holds. `wine build/mingw/mj.exe` runs the
viewer, `wine build/mingw/mjrender.exe ...` renders (wine's OpenGL is the host's).

#### The Linux release

`mj-linux-x86_64` (about 8 MB) is the viewer alone, the same file as `bin/mj` in
`mj-linux-x86_64.tar.gz` (about 12 MB), which unpacks into `mj-linux-x86_64/`:

- `bin/`: `mj`, `mjrender`, `mjmesh` and `mjstate`
- `share/mj/states/`: the example states
- `share/licenses/mj/`: the licences
- `share/applications/mj.desktop` and `share/icons/hicolor/256x256/apps/mj.png`: a menu entry
  and its icon (`packaging/linux/`; the icon is `packaging/linux/icon.json`, rendered)

That is what `cmake --install` lays out on Linux, an install prefix rather than the Windows
zip's flat folder, so it installs by copying. For a menu entry:

```sh
tar -xzf mj-linux-x86_64.tar.gz && cd mj-linux-x86_64
cp -r bin share ~/.local/
sed -i "s|^Exec=mj |Exec=$HOME/.local/bin/mj |" ~/.local/share/applications/mj.desktop
```

The `sed` is for desktop sessions without `~/.local/bin` on their `PATH`; the entry itself
says `Exec=mj`. Distribution packages build from source and install with
`cmake --install <build dir> --component app --prefix /usr` (or `DESTDIR=`), which puts the
same files where `Exec=mj` finds them.

The programs are built on Ubuntu 22.04, so they run on glibc 2.35 and newer. Everything else
is linked in: SDL3, the C++ runtime (so the system's newer libstdc++ stays free for Mesa's
drivers), {fmt}, GMP and MPFR. glibc stays a shared library because SDL loads X11, Wayland
and the system's OpenGL (Mesa or the NVIDIA driver) at run time, and `mjrender` loads EGL;
that needs glibc's dynamic loader. `mjrender` and `mj` (for its video export) have an
LGPL-only FFmpeg linked in, with SVT-AV1, VAAPI and NVENC
([Animations and video](#animations-and-video)), and with libva and libdrm for VAAPI. The video driver is the system's: libva loads it (Mesa's `radeonsi_drv_video.so`,
Intel's `iHD_drv_video.so`, …) from the first of `/usr/lib/x86_64-linux-gnu/dri` (Debian,
Ubuntu), `/usr/lib64/dri` (Fedora, openSUSE), `/usr/lib/dri` (Arch), `/usr/lib64/va/drivers`
(Gentoo) and `/run/opengl-driver/lib/dri` (NixOS) that has it. `LIBVA_DRIVERS_PATH` replaces
that list, `LIBVA_DRIVER_NAME` names the driver. Drivers built for a newer libva than the
release's work too (`packaging/linux/libva.patch`). Some distributions build Mesa without
H.264 and HEVC encoding (Fedora, for one); AV1 on the GPU or SVT-AV1 then remains. NVENC needs
the NVIDIA driver 550 or newer.

CI's `linux-release` job builds them in an `ubuntu:22.04` container with
`packaging/linux/build-release.sh`, which fails if a program needs a shared library other
than glibc's. `linux-portable` then smoke-tests the tarball under Xvfb on Ubuntu 22.04, Debian 12
and current Arch, with only Mesa and X installed: `mjrender` images compared with the Arch
build's, a short AV1 video (checked with `ffprobe` on Ubuntu), a small mesh, `mjstate`, and `mj`
started and screenshot (the job's artifacts). The script first builds the static video
libraries (libdrm, libva, nv-codec-headers, SVT-AV1 and FFmpeg, versions and hashes in
`packaging/linux/build-deps.sh`) into `build/linux-deps`, once: about seven minutes on two
cores (`CMAKE_BUILD_PARALLEL_LEVEL`), and CI caches them. That needs `meson nasm curl
xz-utils bzip2` besides the usual build dependencies. The same build locally, with podman
(`build/linux-release/dist/` then holds both files):

```sh
podman run --rm -v "$PWD":/src:ro -v "$PWD/build":/out -e MJ_LINUX_DEPS=/out/linux-deps \
  ubuntu:22.04 bash -c 'sh /src/.github/scripts/apt-deps.sh meson nasm curl xz-utils bzip2 &&
  /src/packaging/linux/build-release.sh /out/linux-release'
```

`packaging/linux/build-deps.sh [PREFIX]` also runs on its own, on any distribution; a build of
mj from source links its FFmpeg with `-DMJ_FFMPEG_PREFIX=PREFIX`.

## Licence

MIT, see [LICENSE](LICENSE): © Joseph Holten and Jan. Third-party licences are in
[third_party/licenses](third_party/licenses).
