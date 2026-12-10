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

- **Tab** (or Enter) shows and hides the side panel with the current settings and all keys.
- Drag with the mouse to move, and scroll to zoom.
- The panel's **settings** tab changes the keys and the mouse (with presets for Jan's
  original program, Minecraft-style flying and ParaView's mouse). mj saves them in
  `%APPDATA%\mj\settings.json` on Windows and `~/Library/Application Support/mj/settings.json`
  on macOS, or in a `settings.json` next to `mj.exe` if one is there (a portable copy).
- **F12** saves a picture next to the state file. Opening that picture later (Ctrl+O, dropping
  it onto mj, or `mj picture.png`) brings the same view back.
- **Ctrl+S** saves the current view to the state file (`state.json` if none was opened).
  State files are plain text and can be edited in any editor; mj picks up changes as soon
  as the file is saved.
