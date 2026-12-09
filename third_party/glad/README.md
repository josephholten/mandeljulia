# glad — generated OpenGL / EGL loader

Generated, not hand-written. Do not edit; regenerate instead.

- Generator: [glad](https://github.com/Dav1dde/glad) 2.0.8 (`pip install glad2==2.0.8`)
- Specs: the Khronos XML bundled with that glad release (`--reproducible`, no network fetch)
- License: `(WTFPL OR CC0-1.0) AND Apache-2.0`; `KHR/khrplatform.h` is MIT-style (Khronos)

Regenerate from the repository root:

```sh
.venv/bin/pip install glad2==2.0.8
.venv/bin/glad --quiet --reproducible --api 'gl:core=4.6,egl=1.5' \
  --extensions 'GL_KHR_parallel_shader_compile,GL_ARB_parallel_shader_compile,EGL_MESA_platform_surfaceless,EGL_EXT_platform_base,EGL_EXT_platform_device,EGL_EXT_device_base,EGL_EXT_device_enumeration,EGL_EXT_device_query,EGL_KHR_surfaceless_context,EGL_KHR_create_context' \
  --out-path third_party/glad c --loader
```
