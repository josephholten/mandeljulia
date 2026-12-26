# Getting mj running on Windows and macOS

`mj` is the C++ viewer in this repository. This page is for people who just want to run it
and have not built C++ programs before. Linux users: see [the README](../README.md).

You need a graphics card or chip with OpenGL 4.1 or newer. Every Windows PC and Mac from the
last ten years has one. If mj says otherwise, update the graphics driver.

## Windows

### The easy way: download it

1. Open the repository on GitHub, then **Releases** on the right-hand side.
2. Download `mj-windows-x64.exe` from the newest release. That one file is the whole program;
   put it wherever you like.
3. Double-click it.

`mj-windows-x64.zip` holds the same program plus example views (the `states` folder).

Windows may warn "Windows protected your PC", because the program is not signed by a
company. Click **More info**, then **Run anyway**. You only have to do this once.

To open one of the example views, drag a file from the `states` folder onto the mj window.

### Building it yourself

Do this only if you want to change the code, or if there is no release yet.

1. **Install Visual Studio Community.** It is free; the 2022 version or newer works. Get it
   from <https://visualstudio.microsoft.com/downloads/>. While it installs, tick the workload
   **Desktop development with C++**. In the list on the right, make sure **vcpkg package
   manager** is ticked. It fetches the libraries mj uses. Under *Individual components*, also
   tick **Git for Windows**. The download is several gigabytes.
2. **Get the code.** Start Visual Studio and choose **Clone a repository**. Paste the
   repository address from GitHub (the green **Code** button) and click **Clone**. For a
   private repository, Visual Studio asks you to sign in to GitHub.
3. **Choose the configuration.** Visual Studio finds the build setup on its own. In the
   toolbar drop-down that lists configurations, choose **Windows, Visual Studio**. The first
   configure downloads and compiles the libraries mj uses (SDL, Dear ImGui and a few small
   ones), which takes about ten minutes. Later builds reuse them.
4. **Build and run.** Choose `mj.exe` as the startup item (the green ▶ button's drop-down)
   and press **F5**.

From the command line instead: open **Developer PowerShell for VS** from the Start menu, go to
the code folder, and run:

```powershell
cmake --preset windows
cmake --build --preset windows
.\build\windows\Release\mj.exe states\mandelbrot.json
```

This build leaves out two things the download has: video output (`mjrender --video`) and
deep zoom beyond 1e-23. Adding `-DVCPKG_MANIFEST_FEATURES="video;deepzoom"` to the first
command includes them, but vcpkg then also compiles FFmpeg and MPFR, which takes an hour or
more the first time. The download itself is built on Linux; see the README's *Releases*.

## macOS

There is no ready-made download for macOS yet; building takes about ten minutes. You need
macOS 13.3 (Ventura) or newer.

1. **Install Apple's command line tools.** Open **Terminal** (press Cmd+Space and type
   "Terminal"), paste the following line and press Enter, then confirm the dialog:

   ```sh
   xcode-select --install
   ```

2. **Install Homebrew**, the usual package manager for macOS. Paste the command shown on
   <https://brew.sh> into Terminal. At the end it prints two or three lines starting with
   `echo` or `eval`: run those too.
3. **Install the build tools:**

   ```sh
   brew install cmake ninja sdl3 yyjson doctest git mpfr
   ```

4. **Get the code and build it:**

   ```sh
   git clone <repository address from the green Code button on GitHub>
   cd <the folder git created>
   cmake --preset macos
   cmake --build --preset macos
   ```

5. **Run it:**

   ```sh
   ./build/macos/mj states/mandelbrot.json
   ```

To update later, run `git pull` and then `cmake --build --preset macos` again in that folder.

macOS supports OpenGL only up to version 4.1 and marks it as deprecated. mj uses 4.1
there, and it works, but the Mac version gets less testing than the others.

## Using mj

- The **backtick** (the key left of 1) or the *menu* button shows and hides the side panel with
  the current settings; its *help* tab lists all keys.
- Drag with the mouse to move, and scroll to zoom. W/A/S/D and Space/C move too, the arrows and
  Q/E turn, and Shift takes them into the 4th dimension. Ctrl+Z undoes.
- **Enter** opens the panel at its console, where commands such as `center c=-0.75+0.1i` go to
  exact places; `help` lists them.
- The panel's **settings** tab changes the keys and the mouse (with presets for mj's
  earlier keys, Jan's original program, Minecraft-style flying and ParaView's mouse). mj saves them in
  `%APPDATA%\mj\settings.json` on Windows and `~/Library/Application Support/mj/settings.json`
  on macOS, or in a `settings.json` next to `mj.exe` if one is there (a portable copy).
- **F12** saves a picture next to the state file. Opening that picture later (Ctrl+O, dropping
  it onto mj, or `mj picture.png`) brings the same view back.
- The panel's **look** menu gives the view a material (Jan's presets: chrome, gold, glass and
  others) without moving it. **saved views** in the *quick* tab keeps views under a name, in a
  `views` folder next to `settings.json`, and goes back to them.
- **Ctrl+S** saves the current view to the state file (`state.json` if none was opened).
  State files are plain text and can be edited in any editor; mj picks up changes as soon
  as the file is saved.

## Hot reload (development)

For working on mj's C++ code: a running mj switches to new code after each build, without
closing its window or losing the view. The `dev` preset has it on (the CMake option
`MJ_HOT_RELOAD`); every other build, the releases and the web build are a single program as
before. It needs SDL3 as a shared library: the system's or Homebrew's, or the one that is
downloaded otherwise; not vcpkg's static one of the `windows` preset, nor the `mingw` preset's.

```sh
cmake --preset dev                 # once; or cmake build/dev -DMJ_HOT_RELOAD=ON
cmake --build --preset dev
./build/dev/mj states/jan_default.json &
# edit src/app/, src/core/, src/gpu/ ..., then
cmake --build --preset dev
```

`mj` is then a small host that owns the window, and the viewer itself is a library next to it
(`libmj_app.so`, `mj_app.dll`). Half a second after the build has written a new one, mj loads
it and the overlay says "code reloaded in 40 ms". **F5** reloads at once, even unchanged code.
mj loads copies, in `build/dev/hot/`, so that the build can replace the library meanwhile;
they are removed when mj exits.

A reload goes through text: the old code saves the view, tears itself down and the new code
starts from that. What survives: the view, the state file and whether the view differs from
it, an open path, where it is and whether it plays, the overlay shown or hidden and its size,
flying, what +/− made of the speeds, the values given to the wheel, the undo steps, approach and
upright, and the last message. What starts
afresh: the other settings (read from `settings.json` again), the console's log, the overlay's tab, the resolution (it climbs
back within a second), and a running mesh export or reference orbit.

Limits:

- If the new library does not load, or its start fails (an exception or an error), the old
  code keeps running, restarted from the saved view, and the overlay says why. Fix the code
  and build again.
- A crash in the new code (a segfault, an assertion) ends mj like any crash.
- Changes to the host itself (`src/app/hot_reload_host.cpp`, `module_loader.cpp`) or to the
  interface between host and library (`src/app/hot_reload.hpp`) need mj restarted; a library
  with another interface version is refused with a message saying so.
- Shaders and state files are hot-reloaded in every development build anyway, without this.
