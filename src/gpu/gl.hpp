#pragma once

// The one place that decides where GL comes from: glad on desktop, the browser's WebGL2
// through Emscripten's GLES3 headers on the web.

#ifdef __EMSCRIPTEN__
#include <GLES3/gl3.h>
#else
#include <glad/gl.h>
#endif
