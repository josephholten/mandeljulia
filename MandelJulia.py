"""MandelJulia V3.6.14 
Interactive 4D fractal and optical test-scene viewer with robust tiled PNG export and responsive settings.

Controls
--------
W/S, A/D, Space/C, E/Q : Move along the camera's local 4D axes.
Arrow keys              : Rotate the camera.
1-6 (Shift reverses)    : Rotate in one of the six 4D coordinate planes.
F1-F4                   : Face +X, +Y, +Z, or +W; simultaneous chords select 4D diagonals.
Hold multiple F-keys together for every positive-axis diagonal combination.
F11                     : Toggle fullscreen.
Left mouse button       : Capture/release-look mode (Escape releases it).
Mouse wheel             : Rotate in the x-w plane.
Shift + movement keys    : Approach a visible fractal surface without crossing it.
Right mouse button      : Grab the light; double right-click places it in front
                          of the camera.
Enter                   : Open/close settings.
F12                     : Render a tiled high-resolution screenshot.
R                       : Reset camera position and orientation.

The interactive renderer and screenshot renderer use the same currently active
shader variant. Screenshot quality settings remain independent from interactive
quality settings.

"""

from __future__ import annotations

__version__ = "3.6.14"


"""TODO:
For Ghost-rays make them more efficcient by say, option: rendering no shadow, no reflection etc. and reducing their interationcount or allowing greater distance hits.
Make Screenshot variables, try to cap the maximal cost so that the program doesn't crash
"""

import colorsys
import hashlib
import json
import os
import csv
from copy import deepcopy
import math
import struct
import subprocess
import sys
import time
import zlib
import ctypes
from dataclasses import dataclass, field
from datetime import datetime
from pathlib import Path
from typing import Callable
import re


# =============================================================================
# Complex-function graph expression compiler
# =============================================================================

COMPLEX_GRAPH_DEFAULT_EXPRESSION = "log(z)+z^2-x-2y"
_COMPLEX_GRAPH_FUNCTIONS = {"exp", "log", "arg", "sin", "cos", "tan", "sqrt"}
_COMPLEX_GRAPH_ATOMS = ("sqrt", "exp", "log", "arg", "sin", "cos", "tan", "pi", "e", "x", "y", "z")


def _complex_graph_tokens(expression: str):
    """Tokenize expressions, splitting adjacent known names for implicit products."""
    if not isinstance(expression, str) or not expression.strip():
        raise ValueError("Enter a complex function, for example log(z)+z^2-x-2y.")
    raw = []
    i = 0
    text = expression.strip()
    if len(text) > 512:
        raise ValueError("Function is too long (maximum 512 characters).")
    while i < len(text):
        if text[i].isspace():
            i += 1; continue
        number = re.match(r"(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?", text[i:])
        if number:
            raw.append(("number", number.group(0)))
            i += len(number.group(0)); continue
        if text[i].isalpha() or text[i] == "_":
            j = i
            while j < len(text) and (text[j].isalpha() or text[j] == "_"):
                j += 1
            word = text[i:j].lower()
            # Greedy longest-match splitting supports xlog(y), 2z, and xyz.
            k = 0
            while k < len(word):
                atom = next((a for a in _COMPLEX_GRAPH_ATOMS if word.startswith(a, k)), None)
                if atom is None:
                    raise ValueError(f"Unknown name '{word[k:]}' in function. Use only z, x, y and the supported functions.")
                raw.append(("name", atom))
                k += len(atom)
            i = j; continue
        if text[i] in "+-*/^()":
            raw.append((text[i], text[i])); i += 1; continue
        raise ValueError(f"Unsupported character {text[i]!r} in function.")

    # Insert multiplication where adjacent values imply a product. A function
    # name followed by '(' remains a call; a preceding value followed by a
    # function name becomes multiplication (e.g. xlog(y)).
    typed = []
    for kind, value in raw:
        if kind == "name":
            if value in ("x", "y", "z"):
                typed.append(("variable", value))
            elif value in ("pi", "e"):
                typed.append(("constant", value))
            else:
                typed.append(("function", value))
        else:
            typed.append((kind, value))
    result = []
    end_value = {"number", "variable", "constant", ")"}
    start_value = {"number", "variable", "constant", "function", "("}
    for token in typed:
        if result:
            prev_kind = result[-1][0]
            kind = token[0]
            if prev_kind in end_value and kind in start_value:
                result.append(("*", "*"))
        result.append(token)
    if len(result) > 256:
        raise ValueError("Function is too complex (maximum 256 tokens).")
    return result


class _ComplexGraphParser:
    def __init__(self, expression):
        self.tokens = _complex_graph_tokens(expression)
        self.index = 0

    def peek(self):
        return self.tokens[self.index] if self.index < len(self.tokens) else ("eof", "")

    def take(self, kind=None):
        token = self.peek()
        if kind is not None and token[0] != kind:
            raise ValueError(f"Expected '{kind}' but found '{token[1] or 'end of expression'}'.")
        self.index += 1
        return token

    def parse(self):
        node = self.expression(0)
        if self.peek()[0] != "eof":
            raise ValueError(f"Unexpected token '{self.peek()[1]}'.")
        return node

    def expression(self, minimum_precedence):
        kind, value = self.take()
        if kind == "number":
            left = ("number", float(value))
        elif kind == "variable":
            left = ("variable", value)
        elif kind == "constant":
            left = ("constant", value)
        elif kind == "+":
            left = self.expression(30)
        elif kind == "-":
            left = ("neg", self.expression(30))
        elif kind == "(":
            left = self.expression(0)
            self.take(")")
        elif kind == "function":
            self.take("(")
            argument = self.expression(0)
            self.take(")")
            left = ("call", value, argument)
        else:
            raise ValueError(f"Expected a number, z, x, y, function, or '('. Found '{value or 'end of expression'}'.")

        precedence = {"+": 10, "-": 10, "*": 20, "/": 20, "^": 40}
        while True:
            op = self.peek()[0]
            level = precedence.get(op, -1)
            if level < minimum_precedence:
                break
            self.take()
            # Power is right-associative; the other binary operators are left-associative.
            right = self.expression(level if op == "^" else level + 1)
            left = ("binary", op, left, right)
        return left


def _complex_graph_glsl(node):
    kind = node[0]
    if kind == "number":
        value = float(node[1])
        if not math.isfinite(value): raise ValueError("Function contains a non-finite number.")
        literal = format(value, ".9g")
        if "." not in literal and "e" not in literal.lower(): literal += ".0"
        return f"cd_const({literal})"
    if kind == "constant":
        return "cd_const(3.141592653589793)" if node[1] == "pi" else "cd_const(2.718281828459045)"
    if kind == "variable":
        return {"z": "zv", "x": "xv", "y": "yv"}[node[1]]
    if kind == "neg": return f"cd_neg({_complex_graph_glsl(node[1])})"
    if kind == "call": return f"cd_{node[1]}({_complex_graph_glsl(node[2])})"
    if kind == "binary":
        a, b = _complex_graph_glsl(node[2]), _complex_graph_glsl(node[3])
        fn = {"+": "add", "-": "sub", "*": "mul", "/": "div", "^": "pow"}[node[1]]
        return f"cd_{fn}({a}, {b})"
    raise ValueError("Unsupported expression node.")


def compile_complex_graph_expression(expression: str) -> str:
    """Parse user syntax and return a GLSL expression using complex dual values."""
    tree = _ComplexGraphParser(expression).parse()
    return _complex_graph_glsl(tree)


COMPLEX_FUNCTION_EXPRESSION = COMPLEX_GRAPH_DEFAULT_EXPRESSION
COMPLEX_GRAPH_GLSL_BODY = compile_complex_graph_expression(COMPLEX_FUNCTION_EXPRESSION)
COMPLEX_GRAPH_COLORING_MODES = ("Complex", "Absolute value")
COMPLEX_GRAPH_COLORING_MODE = "Complex"
COMPLEX_GRAPH_COLORING_MODE_IDS = {name: index for index, name in enumerate(COMPLEX_GRAPH_COLORING_MODES)}
# Coordinate reference overlays. 0=off, 1=4D axis vectors, 2=translucent
# coordinate hyperplanes. Input-coordinate grid lines are specific to the graph.
SCENE_AXIS_DISPLAY = "Off"
SCENE_AXIS_DISPLAY_MODES = ("Off", "Axis vectors", "See-through planes")
SCENE_AXIS_DISPLAY_IDS = {name: index for index, name in enumerate(SCENE_AXIS_DISPLAY_MODES)}
COMPLEX_GRAPH_INPUT_LINES = False
COMPLEX_GRAPH_LINE_DETAIL = 6.0  # grid lines per world-space unit
GHOST_OVERLAY_ENABLED = False
GHOST_OVERLAY_STRENGTH = 0.50
GHOST_OVERLAY_ANGLE = 5.75  # degrees; matches the previous 0.72 lateral tilt
GHOST_OVERLAY_RAY_COUNT = 1  # samples per sign of the missing 4D direction
SURFACE_GLOW = 0.18  # unlit base contribution retained in every scene


import numpy as np
import pygame
import tkinter as tk
from PIL import Image, ImageTk
from OpenGL.GL import (
    GL_ARRAY_BUFFER,
    GL_CLAMP_TO_EDGE,
    GL_COLOR_ATTACHMENT0,
    GL_COLOR_BUFFER_BIT,
    GL_FALSE,
    GL_FLOAT,
    GL_FRAGMENT_SHADER,
    GL_FRAMEBUFFER,
    GL_FRAMEBUFFER_COMPLETE,
    GL_NEAREST,
    GL_RGBA,
    GL_RGBA8,
    GL_STATIC_DRAW,
    GL_TEXTURE_2D,
    GL_TEXTURE_MAG_FILTER,
    GL_TEXTURE_MIN_FILTER,
    GL_TEXTURE_WRAP_S,
    GL_TEXTURE_WRAP_T,
    GL_TRIANGLES,
    GL_UNSIGNED_BYTE,
    GL_VERSION,
    GL_EXTENSIONS,
    GL_NUM_EXTENSIONS,
    GL_COMPILE_STATUS,
    GL_LINK_STATUS,
    GL_VERTEX_SHADER,
    glBindBuffer,
    glBindFramebuffer,
    glBindTexture,
    glBindVertexArray,
    glBufferData,
    glCheckFramebufferStatus,
    glClear,
    glDeleteBuffers,
    glDeleteFramebuffers,
    glDeleteProgram,
    glDeleteTextures,
    glDeleteVertexArrays,
    glDrawArrays,
    glDrawBuffer,
    glDrawBuffers,
    glEnableVertexAttribArray,
    glFramebufferTexture2D,
    glFinish,
    glGenBuffers,
    glGenFramebuffers,
    glGenTextures,
    glGenVertexArrays,
    glGetString,
    glGetStringi,
    glGetIntegerv,
    glCreateShader,
    glShaderSource,
    glCompileShader,
    glGetShaderiv,
    glGetShaderInfoLog,
    glCreateProgram,
    glAttachShader,
    glLinkProgram,
    glGetProgramiv,
    glGetProgramInfoLog,
    glDeleteShader,
    glDetachShader,
    glGetUniformLocation,
    glReadBuffer,
    glReadPixels,
    glTexImage2D,
    glTexParameteri,
    glUniform1f,
    glUniform1i,
    glUniform2f,
    glUniform3f,
    glUniform4fv,
    glUniformMatrix4fv,
    glUseProgram,
    glVertexAttribPointer,
    glViewport,
)
from OpenGL.GL.shaders import compileProgram, compileShader
try:
    # Optional entry points/constants are feature-detected after context creation.
    from OpenGL import GL as _gl
except Exception:  # pragma: no cover - PyOpenGL normally provides this module
    _gl = None
from pygame.locals import DOUBLEBUF, OPENGL
from tkinter import colorchooser, filedialog, messagebox, ttk


# =============================================================================
# 1. Application configuration
# =============================================================================

WIDTH, HEIGHT = 1000, 800
WINDOW_TITLE = "MandelJulia V3.6.13"

# Build an optional standalone Windows executable by setting this to True and
# running this file once. Requires: python -m pip install pyinstaller
# This packages Python; GPU shader programs are still compiled by the driver at launch.
BUILD_EXE_ON_STARTUP = False
# Precompile every shader variant at startup so changing material/scene does not
# trigger a surprise compile stall during use. The splash reports each variant.
PRECOMPILE_ALL_SHADER_VARIANTS = False
# Driver program binaries are cached per source, scene variant, GPU and driver.
PERSISTENT_SHADER_CACHE_ENABLED = True
SHADER_CACHE_DIRECTORY = Path.home() / ".mandeljulia" / "shader_cache"
# Optional cold-link benchmark. Enable explicitly; some Intel driver links may
# take many minutes, so this is deliberately NOT run during normal startup.
RUN_SHADER_VARIANT_BENCHMARK = False
RUN_SHADER_COMPONENT_ABLATION_BENCHMARK = False
SHADER_ABLATION_BENCHMARK_VARIANT = "default"
# Start with one ablation; add groups after recording each result.
SHADER_ABLATION_COMPONENTS_TO_TEST = ("glass_transmission",)
SHADER_BUILD_LOG_PATH = Path.home() / ".mandeljulia" / "shader_builds.csv"
# Query-based GPU timing is asynchronous; it never waits for the current frame.
PERFORMANCE_DIAGNOSTICS_ENABLED = True
PERFORMANCE_LOG_PATH = Path.home() / ".mandeljulia" / "performance.csv"
# Interactive primary-hit -> deferred-lighting -> screen-space optical passes.
GBUFFER_MULTIPASS_ENABLED = True
SEPARATE_SHADOW_PASS_ENABLED = True
GBUFFER_FORMAT_RGBA16F = 0x881A
GBUFFER_ATTACHMENT_COUNT = 5
# Progressive temporal anti-aliasing is interactive-only; screenshot tiles remain deterministic.
TEMPORAL_AA_ENABLED = True
TEMPORAL_AA_MAX_HISTORY = 64

# Interactive ray marching.
MAX_ITERATION = 500
MAX_STEPS = 600
STEP_SIZE = 0.005
MAX_DISTANCE = 8.0

# The shader compares dot(z, z) with this squared-magnitude threshold.
# The value 4.0 is retained to preserve the script's actual runtime behavior.
ESCAPE_RADIUS_SQUARED = 4.0
ESCAPE_THRESHOLD_MODE = "Fixed origin radius"
ESCAPE_THRESHOLD_MODES = ("Fixed origin radius", "Parameter-dependent sqrt(4|c|+1)+1")
ESCAPE_THRESHOLD_MODE_IDS = {name: index for index, name in enumerate(ESCAPE_THRESHOLD_MODES)}
PARAMETER_OFFSET_X = 0.0
PARAMETER_OFFSET_Y = 0.0
BOUND_RADIUS = 2.5
FOV = 60.0
# Perspective is the original projection and remains the default. These modes
# alter primary-ray origins/directions only; secondary optical rays stay physical.
PROJECTION_MODE = "Perspective projection"
# 0 = perspective, 1 = parallel, 2 = reverse in the continuous morph mode.
PROJECTION_MORPH = 0.0
SMOOTH_PROJECTION_MODE = "Smooth projection morph"
PROJECTION_MODE_IDS = {
    "Perspective projection": 0,
    "Parallel projection (orthographic)": 1,
    "Isometric projection": 2,
    "Oblique projection": 3,
    "Curvilinear perspective": 4,
    "Reverse perspective": 5,
    SMOOTH_PROJECTION_MODE: 6,
}

# Camera/lens effects inspired by physically rendered fractal photography.
# Depth of field is opt-in because it evaluates multiple primary camera rays.
CAMERA_DOF_ENABLED = False
CAMERA_AUTOFOCUS_ENABLED = False
CAMERA_FOCUS_POINT = (0.5, 0.5)  # Normalized OpenGL UV; center by default.
CAMERA_FOCUS_SELECT_REQUESTED = False
CAMERA_ZOOM = 1.0              # 1 = unchanged; >1 zooms in; <1 zooms out.
CAMERA_FOCUS_DISTANCE = 3.0      # World units from camera plane to the focus plane.
CAMERA_APERTURE_RADIUS = 0.07    # Aperture radius in world units; 0 = pinhole.
CAMERA_DOF_SAMPLES = 4           # Supported values: 4, 6, or 8 lens samples.
CAMERA_LENS_DISTORTION = 0.0     # Negative = barrel, positive = pincushion.
CAMERA_VIGNETTE = 0.0            # 0 = disabled, 1 = strong darkening at frame edges.
CAMERA_CHROMATIC_ABERRATION = 0.0  # Normalized edge displacement; 0 = disabled.
CAMERA_EXPOSURE_EV = 0.0         # Exposure in stops.
CAMERA_CONTRAST = 1.0
CAMERA_SATURATION = 1.0
CAMERA_TONE_MAPPING = "Off"
CAMERA_TONE_MAPPING_MODES = ("Off", "Reinhard", "ACES-inspired")
CAMERA_TONE_MAPPING_IDS = {name: index for index, name in enumerate(CAMERA_TONE_MAPPING_MODES)}

# Camera Bounds
CAMERA_ZOOM_MIN = 0.0
CAMERA_ZOOM_MAX = 16.0
CAMERA_FOCUS_DISTANCE_MIN = 0.0
CAMERA_FOCUS_DISTANCE_MAX = 16.0
CAMERA_APERTURE_RADIUS_MIN = 0.0
CAMERA_APERTURE_RADIUS_MAX = 0.3

# Camera movement and rotation.
MOVE_SPEED = 1.25
SPEED_FACTOR = 1.25
MIN_MOVE_SPEED = 0.0025
MAX_MOVE_SPEED = 50.0
ROTATION_SPEED = 1.0
SCROLL_ROTATION_SPEED = 0.04
KEY_ROTATION_ANGLE = 0.15
MOUSE_SENSITIVITY = 0.003

# Lighting.
LIGHT_RADIUS = 0.005
SHADOW_STEPS = 24
SHADOW_BIAS = 0.02
LIGHT_FOLLOW_DISTANCE = 1.5
DOUBLE_CLICK_MS = 350

# Appearance and quality controls. 2x2 supersampling performs four scene
# samples per output pixel, so it is opt-in for interactive performance.
COLOR_MODE = "Palette"  # Palette, Monochrome, or Fractal-only Ghost; material effects are independent.
CUSTOM_COLOR = (0.30, 0.68, 1.00)  # RGB floats, selected with the color wheel
PALETTE_STYLES = ("Classic", "Electric", "Fire", "Ocean", "Prismatic", "Ice", "Icebox Crystal", "4D Normal", "Distance from movable point", "Camera travel distance", "Complex function", "Absolute value")
FRACTAL_PALETTE_STYLES = tuple(style for style in PALETTE_STYLES if style not in ("Complex function", "Absolute value"))
PALETTE_STYLE = "Classic"
PALETTE_POINT = (0.0, 0.0, 0.0, 0.0)  # 4D anchor for distance-based coloring.
PALETTE_POINT_X = 0.0
PALETTE_POINT_Y = 0.0
PALETTE_POINT_Z = 0.0
PALETTE_POINT_W = 0.0
GHOST_PALETTE_STYLES = ("Neon", "Fire", "Ocean", "Aurora", "Monochrome", "Ice")
GHOST_PALETTE_STYLE = "Neon"
PALETTE_STYLE_IDS = {name: index for index, name in enumerate(PALETTE_STYLES)}
GHOST_PALETTE_STYLE_IDS = {name: index for index, name in enumerate(GHOST_PALETTE_STYLES)}
ANTI_ALIASING = False
METALLIC_ENABLED = False  # Optional material effect for either color style.
DETAIL_SCALE = 0.75  # Exponential detail scale, exposed over 0.1..256.
PREVIEW_TRAVERSAL_MODE = "Larger steps (same range)"  # or "Limit length"
PREVIEW_TRAVERSAL_MODES = ("Larger steps (same range)", "Limit length")
NORMAL_EPSILON = 0.02  # Larger values smooth noisy finite-difference normals.
SHADING_ITERATION_LIMIT = 160  # Cap used for normals/shadows, not primary hits.
# Metallic reflections combine direct highlights with a procedural studio
# environment. Strength 0 disables reflections even when the toggle is on.
METALLIC_REFLECTION_STRENGTH = 1.7
METALLIC_GLOSSINESS = 42.0  # Higher values make the direct highlight sharper.
MATERIAL_MODE = "Standard"  # Standard, Metallic, Dielectric, Glass, Mirror
MATERIAL_ROUGHNESS = 0.18  # 0 = sharp environment reflections; 1 = diffuse/soft
MATERIAL_IOR = 1.46
MATERIAL_TRANSMISSION = 0.78
# Bounded secondary glass-path budget. The path starts at the far side of the
# bounding sphere and marches inward; most orbit checks stop at a low cap.
GLASS_PATH_STEPS = 80       # GUI clamps to 12..192; higher is slower but less likely to skip thin features.
GLASS_ITERATION_CAP = 64    # Low-cost escape test for far-side samples; candidate hits get a bounded verification pass.
# Multi-object optical paths are opt-in so the default shader cost is unchanged.
MULTI_BOUNCE_ENABLED = True
MAX_OPTICAL_BOUNCES = 3  # Default to three optical interfaces/bounces; user-selectable cap is 1..16.
GEOMETRY_RENDER_STEP_BUDGET = 512  # Internal cap; non-fractal modes do not expose fractal step controls.
SMOOTH_ESCAPE_COLORING = False
SMOOTH_COLOR_SCALE = 1.2
DISTANCE_ESTIMATION_ENABLED = False  # Available for all orbit fractals; test-object SDF/Menger traversal uses its own distance/voxel method.
DISTANCE_ESTIMATION_HIT_THRESHOLD = STEP_SIZE  # World-space DE at/below which an escaped sample is accepted as the surface.

# Optional world floor. The plane is a 3D hyperplane in the 4D world (x,z,w span it).
FLOOR_ENABLED = False
FLOOR_HEIGHT = -1.15
FLOOR_COLOR = (0.32, 0.34, 0.38)
FLOOR_MATERIAL_MODE = "Standard"  # Standard, Metallic, Mirror
FLOOR_ROUGHNESS = 0.32
FLOOR_REFLECTION_STRENGTH = 1.0
FLOOR_SHADOWS_ENABLED = True  # Optional cast-shadow pass for direct illumination on the floor.

# Navigation and optical observer marker.
WORLD_UP_LOCK = False  # Keep world-Y fixed while moving; deliberately disabled by default.
USER_SPHERE_ENABLED = False
USER_SPHERE_COLOR = (0.95, 0.36, 0.16)
USER_SPHERE_RADIUS = 0.055
USER_SPHERE_DISTANCE = 0.12  # Centre offset behind camera along the opposite view direction.

# Optional half-space clip plane. Only points with signed distance >= 0 are rendered.
DIVIDER_ENABLED = False
DIVIDER_POINT = (0.0, 0.0, 0.0, 0.0)
DIVIDER_NORMAL = (0.0, 1.0, 0.0, 0.0)
DIVIDER_KEEP_POSITIVE = True  # False mirrors the kept half-space across the divider.

# Test geometry mode makes it possible to tune materials/refraction without the
# cost and irregularity of the 4D fractal. Geometry surfaces are thin shells
# around an ideal 4D surface; thickness is the total shell width.
OBJECT_MODE = "Fractal"  # Fractal, primitives, Multi-Object Scene, Complex Function Graph
# Fractal equation used when OBJECT_MODE == "Fractal". The original complex-pair
# 4D MandelJulia representation remains the default for backwards compatibility.
FRACTAL_TYPES = (
    "Complex 4D (legacy MandelJulia)",
    "Quaternion Mandelbrot",
    "Quaternion Julia",
)
FRACTAL_TYPE = FRACTAL_TYPES[0]
FRACTAL_TYPE_IDS = {name: index for index, name in enumerate(FRACTAL_TYPES)}
# Quaternion coordinates are ordered (x, y, z, w), where xyz is the vector part
# and w is the real/scalar part. These are the fixed background/orbit parameters.
QUATERNION_Z0 = (0.0, 0.0, 0.0, 0.0)
QUATERNION_C = (-0.20, 0.70, 0.0, 0.30)
GEOMETRY_RADIUS = 1.0       # Sphere radius / cube half-width / Clifford radius / Menger half-width
GEOMETRY_RADIUS_2 = 0.85    # Clifford major radius 2 (only relevant for Clifford Torus)
GEOMETRY_THICKNESS = 0.12   # Total shell thickness used for visible and refractive boundaries
MENGER_ITERATIONS = 4       # Finite resolution of the 4D generalized Menger sponge (1..7)
OBJECT_MODE_IDS = {"Fractal": 0, "4D Sphere": 1, "4D Cube": 2, "Clifford Torus": 3, "Menger Sponge": 4, "Multi-Object Scene": 5, "Complex Function Graph": 6}
SCENE_OBJECT_TYPE_IDS = {"Sphere": 1, "Cube": 2, "Clifford Torus": 3}
MAX_SCENE_OBJECTS = 8
SCENE_MATERIAL_MODE_IDS = {"Global": -1, "Standard": 0, "Metallic": 1, "Dielectric": 2, "Glass": 3, "Mirror": 4}
FLOOR_MATERIAL_MODE_IDS = {"Standard": 0, "Metallic": 1, "Mirror": 2}
DEFAULT_SCENE_OBJECTS = [
    {"name": "Sphere A", "type": "Sphere", "position": [-0.62, -0.02, 0.10, 0.0], "radius": 0.43, "radius2": 0.38, "thickness": 0.11, "material": "Global", "color": [0.95, 0.32, 0.18], "roughness": 0.18, "reflection_strength": 1.7, "ior": 1.46, "transmission": 0.78},
    {"name": "Cube A", "type": "Cube", "position": [0.55, -0.02, 0.05, 0.0], "radius": 0.32, "radius2": 0.32, "thickness": 0.10, "material": "Global", "color": [0.18, 0.72, 1.00], "roughness": 0.18, "reflection_strength": 1.7, "ior": 1.46, "transmission": 0.78},
    {"name": "Torus A", "type": "Clifford Torus", "position": [0.0, 0.57, 0.08, 0.0], "radius": 0.38, "radius2": 0.32, "thickness": 0.09, "material": "Global", "color": [0.76, 0.35, 1.00], "roughness": 0.18, "reflection_strength": 1.7, "ior": 1.46, "transmission": 0.78},
]
SCENE_OBJECTS = deepcopy(DEFAULT_SCENE_OBJECTS)
COLOR_MODE_IDS = {"Palette": 0, "Monochrome": 1, "Ghost": 2}
DEFAULT_APPEARANCE = {
    "COLOR_MODE": COLOR_MODE,
    "CUSTOM_COLOR": CUSTOM_COLOR,
    "PALETTE_STYLE": PALETTE_STYLE,
    "GHOST_OVERLAY_ENABLED": GHOST_OVERLAY_ENABLED,
    "GHOST_OVERLAY_STRENGTH": GHOST_OVERLAY_STRENGTH,
    "GHOST_OVERLAY_ANGLE": GHOST_OVERLAY_ANGLE,
    "GHOST_OVERLAY_RAY_COUNT": GHOST_OVERLAY_RAY_COUNT,
    "SURFACE_GLOW": SURFACE_GLOW,
    "PALETTE_POINT": PALETTE_POINT,
    "GHOST_PALETTE_STYLE": GHOST_PALETTE_STYLE,
    "ESCAPE_THRESHOLD_MODE": ESCAPE_THRESHOLD_MODE,
    "FRACTAL_TYPE": FRACTAL_TYPE,
    "QUATERNION_Z0": QUATERNION_Z0,
    "QUATERNION_C": QUATERNION_C,
    "WORLD_UP_LOCK": WORLD_UP_LOCK,
    "USER_SPHERE_ENABLED": USER_SPHERE_ENABLED,
    "USER_SPHERE_COLOR": USER_SPHERE_COLOR,
    "USER_SPHERE_RADIUS": USER_SPHERE_RADIUS,
    "USER_SPHERE_DISTANCE": USER_SPHERE_DISTANCE,
    "DIVIDER_ENABLED": DIVIDER_ENABLED,
    "DIVIDER_POINT": DIVIDER_POINT,
    "DIVIDER_NORMAL": DIVIDER_NORMAL,
    "DIVIDER_KEEP_POSITIVE": DIVIDER_KEEP_POSITIVE,
    "ANTI_ALIASING": ANTI_ALIASING,
    "PROJECTION_MODE": PROJECTION_MODE,
    "PROJECTION_MORPH": PROJECTION_MORPH,
    "CAMERA_DOF_ENABLED": CAMERA_DOF_ENABLED,
    "CAMERA_AUTOFOCUS_ENABLED": CAMERA_AUTOFOCUS_ENABLED,
    "CAMERA_FOCUS_POINT": CAMERA_FOCUS_POINT,
    "CAMERA_ZOOM": CAMERA_ZOOM,
    "CAMERA_FOCUS_DISTANCE": CAMERA_FOCUS_DISTANCE,
    "CAMERA_APERTURE_RADIUS": CAMERA_APERTURE_RADIUS,
    "CAMERA_DOF_SAMPLES": CAMERA_DOF_SAMPLES,
    "CAMERA_LENS_DISTORTION": CAMERA_LENS_DISTORTION,
    "CAMERA_VIGNETTE": CAMERA_VIGNETTE,
    "CAMERA_CHROMATIC_ABERRATION": CAMERA_CHROMATIC_ABERRATION,
    "CAMERA_EXPOSURE_EV": CAMERA_EXPOSURE_EV,
    "CAMERA_CONTRAST": CAMERA_CONTRAST,
    "CAMERA_SATURATION": CAMERA_SATURATION,
    "CAMERA_TONE_MAPPING": CAMERA_TONE_MAPPING,
    "METALLIC_ENABLED": METALLIC_ENABLED,
    "METALLIC_REFLECTION_STRENGTH": METALLIC_REFLECTION_STRENGTH,
    "METALLIC_GLOSSINESS": METALLIC_GLOSSINESS,
    "MATERIAL_MODE": MATERIAL_MODE,
    "MATERIAL_ROUGHNESS": MATERIAL_ROUGHNESS,
    "MATERIAL_IOR": MATERIAL_IOR,
    "MATERIAL_TRANSMISSION": MATERIAL_TRANSMISSION,
    "GLASS_PATH_STEPS": GLASS_PATH_STEPS,
    "GLASS_ITERATION_CAP": GLASS_ITERATION_CAP,
    "MULTI_BOUNCE_ENABLED": MULTI_BOUNCE_ENABLED,
    "MAX_OPTICAL_BOUNCES": MAX_OPTICAL_BOUNCES,
    "SMOOTH_ESCAPE_COLORING": SMOOTH_ESCAPE_COLORING,
    "SMOOTH_COLOR_SCALE": SMOOTH_COLOR_SCALE,
    "DISTANCE_ESTIMATION_ENABLED": DISTANCE_ESTIMATION_ENABLED,
    "DISTANCE_ESTIMATION_HIT_THRESHOLD": DISTANCE_ESTIMATION_HIT_THRESHOLD,
    "OBJECT_MODE": OBJECT_MODE,
    "COMPLEX_FUNCTION_EXPRESSION": COMPLEX_FUNCTION_EXPRESSION,
    "COMPLEX_GRAPH_COLORING_MODE": COMPLEX_GRAPH_COLORING_MODE,
    "SCENE_AXIS_DISPLAY": "Off",
    "GHOST_OVERLAY_ENABLED": False,
    "GHOST_OVERLAY_STRENGTH": 0.30,
    "GHOST_OVERLAY_ANGLE": 5.0,
    "GHOST_OVERLAY_RAY_COUNT": 1,
    "SURFACE_GLOW": 0.18,
    "COMPLEX_GRAPH_INPUT_LINES": False,
    "COMPLEX_GRAPH_LINE_DETAIL": 6.0,
    "GEOMETRY_RADIUS": GEOMETRY_RADIUS,
    "GEOMETRY_RADIUS_2": GEOMETRY_RADIUS_2,
    "GEOMETRY_THICKNESS": GEOMETRY_THICKNESS,
    "MENGER_ITERATIONS": MENGER_ITERATIONS,
    "SCENE_OBJECTS": deepcopy(SCENE_OBJECTS),
    "PREVIEW_TRAVERSAL_MODE": PREVIEW_TRAVERSAL_MODE,
    "FLOOR_ENABLED": FLOOR_ENABLED, "FLOOR_HEIGHT": FLOOR_HEIGHT,
    "FLOOR_COLOR": FLOOR_COLOR, "FLOOR_MATERIAL_MODE": FLOOR_MATERIAL_MODE,
    "FLOOR_ROUGHNESS": FLOOR_ROUGHNESS, "FLOOR_REFLECTION_STRENGTH": FLOOR_REFLECTION_STRENGTH,
    "FLOOR_SHADOWS_ENABLED": FLOOR_SHADOWS_ENABLED,
}

AXIS_VIEW_KEYS = {
    pygame.K_F1: 0,
    pygame.K_F2: 1,
    pygame.K_F3: 2,
    pygame.K_F4: 3,
}

ROTATION_KEYS = {
    pygame.K_1: (0, 1),
    pygame.K_2: (0, 2),
    pygame.K_3: (0, 3),
    pygame.K_4: (1, 2),
    pygame.K_5: (1, 3),
    pygame.K_6: (2, 3),
}

# Settings that are exposed in the Tkinter panel, grouped once here so the UI,
# snapshot logic, and validation cannot silently drift apart.
SETTING_SECTIONS = {
    "Window": ("WIDTH", "HEIGHT"),
    "Fractal mathematics and coloring": (
        "ESCAPE_RADIUS_SQUARED",
        "PARAMETER_OFFSET_X",
        "PARAMETER_OFFSET_Y",
        "SMOOTH_COLOR_SCALE",
        "PALETTE_POINT_X", "PALETTE_POINT_Y", "PALETTE_POINT_Z", "PALETTE_POINT_W",
    ),
    "Interactive rendering": (
        "MAX_ITERATION",
        "MAX_STEPS",
        "STEP_SIZE",
        "MAX_DISTANCE",
        "FOV",
    ),
    "Scene bounds": ("BOUND_RADIUS",),
    "Image quality and performance": (
        "DETAIL_SCALE",
        "NORMAL_EPSILON",
        "SHADING_ITERATION_LIMIT",
    ),
    "Movement and rotation": (
        "MOVE_SPEED",
        "SPEED_FACTOR",
        "MIN_MOVE_SPEED",
        "MAX_MOVE_SPEED",
        "ROTATION_SPEED",
        "SCROLL_ROTATION_SPEED",
        "KEY_ROTATION_ANGLE",
        "MOUSE_SENSITIVITY",
    ),
    "Lighting": (
        "LIGHT_RADIUS",
        "SHADOW_STEPS",
        "SHADOW_BIAS",
        "LIGHT_FOLLOW_DISTANCE",
    ),
    "High-resolution screenshots": (
        "SCREENSHOT_WIDTH",
        "SCREENSHOT_HEIGHT",
        "SCREENSHOT_ITERATIONS",
        "SCREENSHOT_MAX_STEPS",
        "SCREENSHOT_STEP_SIZE",
        "SCREENSHOT_SHADOW_STEPS",
        "SCREENSHOT_TILE_SIZE",
        "SCREENSHOT_RELATIVE_SCALE",
    ),
}
SETTING_NAMES = tuple(
    name for names in SETTING_SECTIONS.values() for name in names
)

INTEGER_SETTINGS = frozenset(
    {
        "WIDTH",
        "HEIGHT",
        "MAX_ITERATION",
        "MAX_STEPS",
        "SHADOW_STEPS",
        "SHADING_ITERATION_LIMIT",
        "SCREENSHOT_WIDTH",
        "SCREENSHOT_HEIGHT",
        "SCREENSHOT_ITERATIONS",
        "SCREENSHOT_MAX_STEPS",
        "SCREENSHOT_SHADOW_STEPS",
        "SCREENSHOT_TILE_SIZE",
        "GLASS_PATH_STEPS",
        "GLASS_ITERATION_CAP",
        "MAX_OPTICAL_BOUNCES",
    }
)

POSITIVE_SETTINGS = frozenset(
    {
        "WIDTH",
        "HEIGHT",
        "MAX_ITERATION",
        "MAX_STEPS",
        "ESCAPE_RADIUS_SQUARED",
        "STEP_SIZE",
        "MAX_DISTANCE",
        "FOV",
        "BOUND_RADIUS",
        "DETAIL_SCALE",
        "NORMAL_EPSILON",
        "SHADING_ITERATION_LIMIT",
        "MOVE_SPEED",
        "SPEED_FACTOR",
        "MIN_MOVE_SPEED",
        "MAX_MOVE_SPEED",
        "ROTATION_SPEED",
        "SCROLL_ROTATION_SPEED",
        "KEY_ROTATION_ANGLE",
        "MOUSE_SENSITIVITY",
        "LIGHT_RADIUS",
        "SHADOW_STEPS",
        "LIGHT_FOLLOW_DISTANCE",
        "SCREENSHOT_WIDTH",
        "SCREENSHOT_HEIGHT",
        "SCREENSHOT_ITERATIONS",
        "SCREENSHOT_MAX_STEPS",
        "SCREENSHOT_STEP_SIZE",
        "SCREENSHOT_SHADOW_STEPS",
        "SCREENSHOT_TILE_SIZE",
        "SCREENSHOT_RELATIVE_SCALE",
        "GLASS_PATH_STEPS",
        "GLASS_ITERATION_CAP",
        "MAX_OPTICAL_BOUNCES",
    }
)

# Settings that can be changed while the app is running and their GLSL uniforms.
SHADER_SETTING_UNIFORMS = {
    "ESCAPE_RADIUS_SQUARED": "uEscapeRadiusSquared",
    "MAX_ITERATION": "uMaxIteration",
    "MAX_STEPS": "uMaxSteps",
    "STEP_SIZE": "uStepSize",
    "DISTANCE_ESTIMATION_HIT_THRESHOLD": "uDistanceEstimationHitThreshold",
    "MAX_DISTANCE": "uMaxDistance",
    "FOV": "uFov",
    "BOUND_RADIUS": "uBoundRadius",
    "LIGHT_RADIUS": "uLightRadius",
    "SHADOW_STEPS": "uShadowSteps",
    "SHADOW_BIAS": "uShadowBias",
    "DETAIL_SCALE": "uDetailScale",
    "NORMAL_EPSILON": "uNormalEpsilon",
    "SHADING_ITERATION_LIMIT": "uShadingIterationLimit",
}


CAMERA_SHADER_UNIFORM_BINDINGS = (
    ("CAMERA_DOF_ENABLED", "uDepthOfFieldEnabled", "int"),
    ("CAMERA_FOCUS_DISTANCE", "uFocusDistance", "float"),
    ("CAMERA_APERTURE_RADIUS", "uApertureRadius", "float"),
    ("CAMERA_DOF_SAMPLES", "uDofSamples", "int"),
    ("CAMERA_LENS_DISTORTION", "uLensDistortion", "float"),
    ("CAMERA_VIGNETTE", "uLensVignette", "float"),
    ("CAMERA_CHROMATIC_ABERRATION", "uChromaticAberration", "float"),
    ("CAMERA_EXPOSURE_EV", "uExposureEV", "float"),
    ("CAMERA_CONTRAST", "uCameraContrast", "float"),
    ("CAMERA_SATURATION", "uCameraSaturation", "float"),
    ("CAMERA_TONE_MAPPING", "uToneMapping", "tone"),
)

def upload_camera_shader_uniforms(locations, changed_names=None):
    """Upload camera shader settings from one shared binding table."""
    for setting_name, uniform_name, value_type in CAMERA_SHADER_UNIFORM_BINDINGS:
        if changed_names is not None and setting_name not in changed_names:
            continue
        value = globals()[setting_name]
        if value_type == "int":
            glUniform1i(locations[uniform_name], int(value))
        elif value_type == "tone":
            glUniform1i(locations[uniform_name], CAMERA_TONE_MAPPING_IDS.get(str(value), 0))
        else:
            glUniform1f(locations[uniform_name], float(value))

def set_camera_effects_neutral(locations):
    """Disable image-space camera effects while rendering screenshot tiles."""
    neutral_values = {
        "uDepthOfFieldEnabled": ("i", 0),
        "uLensDistortion": ("f", 0.0),
        "uLensVignette": ("f", 0.0),
        "uChromaticAberration": ("f", 0.0),
        "uExposureEV": ("f", 0.0),
        "uCameraContrast": ("f", 1.0),
        "uCameraSaturation": ("f", 1.0),
        "uToneMapping": ("i", 0),
    }
    for uniform_name, (kind, value) in neutral_values.items():
        location = locations.get(uniform_name, -1)
        if location < 0:
            continue
        (glUniform1i if kind == "i" else glUniform1f)(location, value)


def build_fixed_uniforms() -> dict[str, float | int]:
    """Return fixed/default shader uniforms from the active module settings."""
    return {
        "uFov": FOV,
        "uCameraZoom": CAMERA_ZOOM,
        "uMaxDistance": MAX_DISTANCE,
        "uStepSize": STEP_SIZE,
        "uDistanceEstimationHitThreshold": DISTANCE_ESTIMATION_HIT_THRESHOLD,
        "uBoundRadius": BOUND_RADIUS,
        "uGeometryRadius": GEOMETRY_RADIUS,
        "uGeometryRadius2": GEOMETRY_RADIUS_2,
        "uGeometryThickness": GEOMETRY_THICKNESS,
        "uMengerIterations": MENGER_ITERATIONS,
        "uEscapeRadiusSquared": ESCAPE_RADIUS_SQUARED,
        "uSmoothColorScale": SMOOTH_COLOR_SCALE,
        "uSmoothEscapeColoring": int(SMOOTH_ESCAPE_COLORING),
        "uMaxSteps": MAX_STEPS,
        "uMaxIteration": MAX_ITERATION,
        "uLightRadius": LIGHT_RADIUS,
        "uShadowSteps": SHADOW_STEPS,
        "uShadowBias": SHADOW_BIAS,
        "uDetailScale": DETAIL_SCALE,
        "uNormalEpsilon": NORMAL_EPSILON,
        "uShadingIterationLimit": SHADING_ITERATION_LIMIT,
    }


FIXED_UNIFORMS = build_fixed_uniforms()


def detail_scale_to_slider(value: float) -> float:
    """Map the 0.1..256 detail scale logarithmically onto a 0..100 slider."""
    value = max(0.1, min(256.0, float(value)))
    return 100.0 * math.log(value / 0.1) / math.log(256.0 / 0.1)


def detail_slider_to_scale(position: float) -> float:
    """Inverse logarithmic slider mapping; each equal slider span is a ratio."""
    position = max(0.0, min(100.0, float(position)))
    return 0.1 * ((256.0 / 0.1) ** (position / 100.0))


def clamp_geometry_parameters(mode: str, radius: float, radius2: float, thickness: float) -> tuple[float, float, float]:
    """Keep test shells hollow and bounded by the renderer's clipping sphere."""
    radius = max(0.15, min(1.4, float(radius)))
    radius2 = max(0.15, min(1.4, float(radius2)))
    thickness = max(0.02, min(0.50, float(thickness)))
    if mode not in ("Fractal", "Menger Sponge", "Multi-Object Scene", "Complex Function Graph"):
        limiting_radius = min(radius, radius2) if mode == "Clifford Torus" else radius
        # Leave a positive inner radius so the shell never fills its hollow core.
        thickness = min(thickness, max(0.02, 1.8 * limiting_radius))
    if mode == "4D Cube":
        # All 4D hypercube corners fit inside the clipping sphere: ||corner||=2*r.
        radius = min(radius, max(0.15, 1.24 - 0.5 * thickness))
    if mode == "Menger Sponge":
        # The generalized 4D sponge's outer hypercube corners have norm 2*r.
        radius = min(radius, 1.24)
    return radius, radius2, thickness


def sanitize_scene_objects(raw_objects) -> list[dict]:
    """Validate and normalize the bounded list of simple test objects."""
    if not isinstance(raw_objects, (list, tuple)):
        return deepcopy(DEFAULT_SCENE_OBJECTS)
    normalized = []
    for index, raw in enumerate(raw_objects[:MAX_SCENE_OBJECTS]):
        if not isinstance(raw, dict):
            continue
        obj_type = raw.get("type", "Sphere")
        if obj_type not in SCENE_OBJECT_TYPE_IDS:
            obj_type = "Sphere"
        position = raw.get("position", [0.0, 0.0, 0.0, 0.0])
        if not isinstance(position, (list, tuple)) or len(position) != 4:
            position = [0.0, 0.0, 0.0, 0.0]
        try:
            position = [float(v) for v in position]
            if not all(math.isfinite(v) for v in position):
                raise ValueError
        except (TypeError, ValueError, OverflowError):
            position = [0.0, 0.0, 0.0, 0.0]
        position = [max(-2.0, min(2.0, v)) for v in position]
        def bounded(key, default, low, high):
            try:
                value = float(raw.get(key, default))
                if not math.isfinite(value):
                    raise ValueError
            except (TypeError, ValueError, OverflowError):
                value = default
            return max(low, min(high, value))
        name = str(raw.get("name", f"{obj_type} {index + 1}")).strip()[:32]
        if not name:
            name = f"{obj_type} {index + 1}"
        existing_names = {item["name"].casefold() for item in normalized}
        if name.casefold() in existing_names:
            base_name = name[:24].rstrip() or f"{obj_type} {index + 1}"
            suffix = 2
            candidate = f"{base_name} {suffix}"
            while candidate.casefold() in existing_names:
                suffix += 1
                candidate = f"{base_name} {suffix}"
            name = candidate[:32]
        material = raw.get("material", "Global")
        if material not in SCENE_MATERIAL_MODE_IDS:
            material = "Global"
        default_colors = ((0.95, 0.32, 0.18), (0.18, 0.72, 1.0), (0.76, 0.35, 1.0))
        raw_color = raw.get("color", default_colors[index % len(default_colors)])
        if not isinstance(raw_color, (list, tuple)) or len(raw_color) != 3:
            raw_color = default_colors[index % len(default_colors)]
        try:
            color = tuple(max(0.0, min(1.0, float(channel))) for channel in raw_color)
            if not all(math.isfinite(channel) for channel in color):
                raise ValueError
        except (TypeError, ValueError, OverflowError):
            color = default_colors[index % len(default_colors)]
        normalized.append({
            "name": name,
            "type": obj_type,
            "position": position,
            "radius": bounded("radius", 0.4, 0.10, 0.90),
            "radius2": bounded("radius2", 0.35, 0.10, 0.90),
            "thickness": bounded("thickness", 0.10, 0.02, 0.50),
            "material": material,
            "color": list(color),
            "roughness": bounded("roughness", 0.18, 0.0, 1.0),
            "reflection_strength": bounded("reflection_strength", 1.7, 0.0, 3.0),
            "ior": bounded("ior", 1.46, 1.0, 2.6),
            "transmission": bounded("transmission", 0.78, 0.0, 1.0),
        })
    return normalized


def scene_object_bound_radius(obj: dict) -> float:
    """Conservative 4D bounding-sphere radius for one shell object."""
    radius = float(obj["radius"])
    radius2 = float(obj["radius2"])
    half_thickness = 0.5 * float(obj["thickness"])
    if obj["type"] == "Sphere":
        return radius + half_thickness
    if obj["type"] == "Cube":
        # A 4D cube corner is distance 2*r from its centre; include shell width.
        return 2.0 * (radius + half_thickness)
    # Clifford torus centreline has ||p|| = sqrt(r1^2 + r2^2).
    return math.hypot(radius, radius2) + half_thickness


def compute_scene_clip_radius(raw_objects) -> float:
    """Compute the scene clipping radius once on the CPU, not per pixel."""
    clip_radius = float(BOUND_RADIUS)
    for obj in sanitize_scene_objects(raw_objects):
        position_radius = math.sqrt(sum(float(v) * float(v) for v in obj["position"]))
        clip_radius = max(clip_radius, position_radius + scene_object_bound_radius(obj) + 0.05)
    return clip_radius


# =============================================================================
# 2. High-resolution screenshot configuration
# =============================================================================

SCREENSHOT_WIDTH = 8000
SCREENSHOT_HEIGHT = 6000
SCREENSHOT_ITERATIONS = 5000
SCREENSHOT_MAX_STEPS = 5000
SCREENSHOT_STEP_SIZE = 0.0005
SCREENSHOT_SHADOW_STEPS = 1000
SCREENSHOT_TILE_SIZE = 400
# Relative mode uses one scale factor for both live-window dimensions. When off,
# the explicit width/height define the output canvas and the live view is fitted
# inside it without cropping or distorting the camera aspect ratio.
SCREENSHOT_RELATIVE_RESOLUTION_ENABLED = False
SCREENSHOT_RELATIVE_SCALE = 2.0

# Use a predictable writable directory rather than the process working directory.
# That distinction matters when launched from a shortcut or as a PyInstaller exe.
if getattr(sys, "frozen", False):
    APP_DIRECTORY = Path(sys.executable).resolve().parent
else:
    APP_DIRECTORY = Path(__file__).resolve().parent
SCREENSHOT_DIRECTORY = APP_DIRECTORY / "Screenshots"
SCREENSHOT_TILE_DIRECTORY = SCREENSHOT_DIRECTORY / "_temporary_tiles"
SAVED_SETTINGS_DIRECTORY = APP_DIRECTORY / "Saved_Settings"
BOOKMARK_FILE = SAVED_SETTINGS_DIRECTORY / "viewpoint_bookmarks.json"
MATERIAL_PROFILE_FILE = SAVED_SETTINGS_DIRECTORY / "material_profiles.json"
RENDER_PROFILE_FILE = SAVED_SETTINGS_DIRECTORY / "render_profiles.json"
EXPORT_PRESET_FILE = SAVED_SETTINGS_DIRECTORY / "export_presets.json"

# Bookmarks capture settings that affect the view, material, and lighting.
BOOKMARK_SETTING_NAMES = tuple(dict.fromkeys(SETTING_NAMES + (
    "COLOR_MODE", "CUSTOM_COLOR", "PALETTE_STYLE", "GHOST_PALETTE_STYLE", "ESCAPE_THRESHOLD_MODE",
    "GHOST_OVERLAY_ENABLED", "GHOST_OVERLAY_STRENGTH", "GHOST_OVERLAY_ANGLE", "GHOST_OVERLAY_RAY_COUNT", "SURFACE_GLOW",
    "PALETTE_POINT_X", "PALETTE_POINT_Y", "PALETTE_POINT_Z", "PALETTE_POINT_W",
    "WORLD_UP_LOCK", "USER_SPHERE_ENABLED", "USER_SPHERE_COLOR", "USER_SPHERE_RADIUS", "USER_SPHERE_DISTANCE",
    "DIVIDER_ENABLED", "DIVIDER_POINT", "DIVIDER_NORMAL", "DIVIDER_KEEP_POSITIVE",
    "ANTI_ALIASING", "PROJECTION_MODE", "PROJECTION_MORPH",
    "CAMERA_DOF_ENABLED", "CAMERA_AUTOFOCUS_ENABLED", "CAMERA_FOCUS_POINT", "CAMERA_ZOOM",
    "CAMERA_FOCUS_DISTANCE", "CAMERA_APERTURE_RADIUS", "CAMERA_DOF_SAMPLES",
    "CAMERA_LENS_DISTORTION", "CAMERA_VIGNETTE", "CAMERA_CHROMATIC_ABERRATION",
    "CAMERA_EXPOSURE_EV", "CAMERA_CONTRAST", "CAMERA_SATURATION", "CAMERA_TONE_MAPPING",
    "METALLIC_ENABLED", "METALLIC_REFLECTION_STRENGTH", "METALLIC_GLOSSINESS", "MATERIAL_MODE",
    "MATERIAL_ROUGHNESS", "MATERIAL_IOR", "MATERIAL_TRANSMISSION",
    "GLASS_PATH_STEPS", "GLASS_ITERATION_CAP", "MULTI_BOUNCE_ENABLED", "MAX_OPTICAL_BOUNCES",
    "SMOOTH_ESCAPE_COLORING", "SMOOTH_COLOR_SCALE", "DISTANCE_ESTIMATION_ENABLED", "DISTANCE_ESTIMATION_HIT_THRESHOLD", "DETAIL_SCALE",
    "OBJECT_MODE", "GEOMETRY_RADIUS", "GEOMETRY_RADIUS_2", "GEOMETRY_THICKNESS",
    "MENGER_ITERATIONS", "SCENE_OBJECTS", "PREVIEW_TRAVERSAL_MODE",
    "COMPLEX_FUNCTION_EXPRESSION", "COMPLEX_GRAPH_COLORING_MODE",
    "SCENE_AXIS_DISPLAY", "COMPLEX_GRAPH_INPUT_LINES", "COMPLEX_GRAPH_LINE_DETAIL",
    "FLOOR_ENABLED", "FLOOR_HEIGHT", "FLOOR_COLOR", "FLOOR_MATERIAL_MODE", "FLOOR_ROUGHNESS", "FLOOR_REFLECTION_STRENGTH", "FLOOR_SHADOWS_ENABLED",
    "ESCAPE_RADIUS_SQUARED", "PARAMETER_OFFSET_X", "PARAMETER_OFFSET_Y",
    "FRACTAL_TYPE", "QUATERNION_Z0", "QUATERNION_C",
    "NORMAL_EPSILON", "SHADING_ITERATION_LIMIT", "FOV", "BOUND_RADIUS", "MAX_ITERATION",
    "MAX_STEPS", "STEP_SIZE", "MAX_DISTANCE", "LIGHT_RADIUS",
    "SHADOW_STEPS", "SHADOW_BIAS",
    "SCREENSHOT_WIDTH", "SCREENSHOT_HEIGHT", "SCREENSHOT_ITERATIONS",
    "SCREENSHOT_MAX_STEPS", "SCREENSHOT_STEP_SIZE", "SCREENSHOT_SHADOW_STEPS",
    "SCREENSHOT_TILE_SIZE", "SCREENSHOT_RELATIVE_SCALE",
    "SCREENSHOT_RELATIVE_RESOLUTION_ENABLED",
)))

MATERIAL_PRESETS = {
    "Chrome": {"color": (0.76, 0.83, 0.92), "strength": 2.05, "glossiness": 82.0, "detail_scale": 0.65, "mode": "Mirror", "roughness": 0.03},
    "Gold": {"color": (1.00, 0.62, 0.16), "strength": 1.85, "glossiness": 54.0, "detail_scale": 0.65, "mode": "Metallic", "roughness": 0.18},
    "Brushed metal": {"color": (0.66, 0.72, 0.78), "strength": 1.45, "glossiness": 18.0, "detail_scale": 0.48, "mode": "Metallic", "roughness": 0.62},
    "Colored titanium": {"color": (0.30, 0.38, 0.92), "strength": 1.90, "glossiness": 58.0, "detail_scale": 0.62, "mode": "Metallic", "roughness": 0.14},
    "Frosted glass": {"color": (0.55, 0.78, 0.95), "strength": 1.35, "glossiness": 28.0, "detail_scale": 0.75, "mode": "Glass", "roughness": 0.36},
    "Clear dielectric": {"color": (0.88, 0.93, 1.00), "strength": 1.0, "glossiness": 48.0, "detail_scale": 0.75, "mode": "Dielectric", "roughness": 0.08},
}


# Capture defaults after all configurable values have been declared.
DEFAULT_SETTINGS = {name: globals()[name] for name in SETTING_NAMES}


def parse_setting(name: str, raw_value: str) -> int | float:
    """Parse and validate one value from the settings panel."""
    try:
        value = int(raw_value) if name in INTEGER_SETTINGS else float(raw_value)
    except (TypeError, ValueError) as error:
        expected = "integer" if name in INTEGER_SETTINGS else "number"
        raise ValueError(f"{name} must be a valid {expected}.") from error

    if not math.isfinite(value):
        raise ValueError(f"{name} must be a finite number.")
    if name in POSITIVE_SETTINGS and value <= 0:
        raise ValueError(f"{name} must be greater than zero.")
    return value


def validate_settings(values: dict[str, int | float]) -> None:
    """Validate cross-setting constraints before mutating live configuration."""
    if values["MIN_MOVE_SPEED"] > values["MAX_MOVE_SPEED"]:
        raise ValueError("MIN_MOVE_SPEED cannot exceed MAX_MOVE_SPEED.")
    if values["FOV"] >= 180:
        raise ValueError("FOV must be less than 180 degrees.")
    if not 0.1 <= values["BOUND_RADIUS"] <= 1000.0:
        raise ValueError("BOUND_RADIUS must be between 0.1 and 1000 world units.")
    if not 0.01 <= values["ESCAPE_RADIUS_SQUARED"] <= 10000.0:
        raise ValueError("ESCAPE_RADIUS_SQUARED must be between 0.01 and 10000.")
    if abs(values["PARAMETER_OFFSET_X"]) > 2.5 or abs(values["PARAMETER_OFFSET_Y"]) > 2.5:
        raise ValueError("Complex parameter offsets must be between -2.5 and 2.5.")
    if not 0.1 <= values["DETAIL_SCALE"] <= 256.0:
        raise ValueError("DETAIL_SCALE must be between 0.1 and 256.")
    if not 0.005 <= values["NORMAL_EPSILON"] <= 0.15:
        raise ValueError("NORMAL_EPSILON must be between 0.005 and 0.15.")
    if values["SHADING_ITERATION_LIMIT"] > 1000:
        raise ValueError("SHADING_ITERATION_LIMIT cannot exceed 1000.")
    if not 0.05 <= values["SMOOTH_COLOR_SCALE"] <= 20.0:
        raise ValueError("SMOOTH_COLOR_SCALE must be between 0.05 and 20.")
    if not 320 <= values["SCREENSHOT_WIDTH"] <= 30000:
        raise ValueError("SCREENSHOT_WIDTH must be between 320 and 30000 pixels.")
    if not 240 <= values["SCREENSHOT_HEIGHT"] <= 30000:
        raise ValueError("SCREENSHOT_HEIGHT must be between 240 and 30000 pixels.")
    if not 64 <= values["SCREENSHOT_TILE_SIZE"] <= 2048:
        raise ValueError("SCREENSHOT_TILE_SIZE must be between 64 and 2048 pixels.")
    if not 0.25 <= values["SCREENSHOT_RELATIVE_SCALE"] <= 16.0:
        raise ValueError("SCREENSHOT_RELATIVE_SCALE must be between 0.25 and 16.")
    if values["SCREENSHOT_ITERATIONS"] > 100000:
        raise ValueError("SCREENSHOT_ITERATIONS cannot exceed 100000.")
    if values["SCREENSHOT_MAX_STEPS"] > 100000:
        raise ValueError("SCREENSHOT_MAX_STEPS cannot exceed 100000.")


def color_to_hex(color: tuple[float, float, float]) -> str:
    """Convert normalized RGB floats to a Tk-compatible hexadecimal color."""
    channels = [max(0, min(255, round(channel * 255))) for channel in color]
    return "#{:02x}{:02x}{:02x}".format(*channels)


def make_color_wheel(size: int = 184) -> Image.Image:
    """Create an interactive hue/saturation wheel with a transparent outside."""
    center = (size - 1) / 2.0
    radius = center - 2.0
    image = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    pixels = image.load()

    for y in range(size):
        dy = center - y
        for x in range(size):
            dx = x - center
            distance = math.hypot(dx, dy) / radius
            if distance > 1.0:
                continue
            hue = (math.atan2(dy, dx) / (2.0 * math.pi)) % 1.0
            red, green, blue = colorsys.hsv_to_rgb(hue, distance, 1.0)
            pixels[x, y] = (
                round(red * 255),
                round(green * 255),
                round(blue * 255),
                255,
            )
    return image


# =============================================================================
# 3. Settings window
# =============================================================================

class SettingsWindow:
    """Scrollable settings and live material editor with persistent viewpoints."""

    def __init__(
        self,
        get_current_state: Callable[[], dict] | None = None,
        on_teleport: Callable[[dict], None] | None = None,
    ):
        self.root = tk.Tk()
        self.root.withdraw()

        self.window = tk.Toplevel(self.root)
        self.window.title("Fractal Settings")
        self.window.geometry("520x850")
        self.window.minsize(430, 560)
        self.window.protocol("WM_DELETE_WINDOW", self.hide)

        self.get_current_state = get_current_state
        self.on_teleport = on_teleport
        self.entries: dict[str, ttk.Entry] = {}
        self.status = tk.StringVar(value="Material controls update live; other settings use Apply.")
        self.settings_changed = False
        self.light_position_changed = False

        self.color_mode_var = tk.StringVar(value=COLOR_MODE)
        self.escape_threshold_var = tk.StringVar(value=ESCAPE_THRESHOLD_MODE)
        self.palette_style_var = tk.StringVar(value=PALETTE_STYLE)
        self.ghost_palette_style_var = tk.StringVar(value=GHOST_PALETTE_STYLE)
        self.world_up_lock_var = tk.BooleanVar(value=WORLD_UP_LOCK)
        self.user_sphere_enabled_var = tk.BooleanVar(value=USER_SPHERE_ENABLED)
        self.user_sphere_radius_var = tk.DoubleVar(value=USER_SPHERE_RADIUS)
        self.user_sphere_distance_var = tk.DoubleVar(value=USER_SPHERE_DISTANCE)
        self.user_sphere_color = tuple(USER_SPHERE_COLOR)
        self.divider_enabled_var = tk.BooleanVar(value=DIVIDER_ENABLED)
        self.divider_point_vars = [tk.DoubleVar(value=v) for v in DIVIDER_POINT]
        self.divider_normal_vars = [tk.DoubleVar(value=v) for v in DIVIDER_NORMAL]
        self.divider_keep_positive_var = tk.BooleanVar(value=DIVIDER_KEEP_POSITIVE)
        self.anti_aliasing_var = tk.BooleanVar(value=ANTI_ALIASING)
        self.projection_mode_var = tk.StringVar(value=PROJECTION_MODE)
        self.projection_morph_var = tk.DoubleVar(value=PROJECTION_MORPH)
        self.projection_morph_label_var = tk.StringVar(value="0.00 · Perspective")
        self.camera_dof_enabled_var = tk.BooleanVar(value=CAMERA_DOF_ENABLED)
        self.camera_autofocus_var = tk.BooleanVar(value=CAMERA_AUTOFOCUS_ENABLED)
        self.camera_zoom_var = tk.DoubleVar(value=CAMERA_ZOOM)
        self.focus_point_readout_var = tk.StringVar(
            value=f"Focus point: {CAMERA_FOCUS_POINT[0]:.2f}, {CAMERA_FOCUS_POINT[1]:.2f}"
        )
        self.focus_distance_readout_var = tk.StringVar(value="Autofocus distance: —")
        self._last_focus_readback_time = 0.0
        self.camera_focus_distance_var = tk.DoubleVar(value=CAMERA_FOCUS_DISTANCE)
        self.camera_aperture_radius_var = tk.DoubleVar(value=CAMERA_APERTURE_RADIUS)
        self.camera_dof_samples_var = tk.StringVar(value=str(CAMERA_DOF_SAMPLES))
        self.camera_lens_distortion_var = tk.DoubleVar(value=CAMERA_LENS_DISTORTION)
        self.camera_vignette_var = tk.DoubleVar(value=CAMERA_VIGNETTE)
        self.camera_chromatic_aberration_var = tk.DoubleVar(value=CAMERA_CHROMATIC_ABERRATION)
        self.camera_exposure_var = tk.DoubleVar(value=CAMERA_EXPOSURE_EV)
        self.camera_contrast_var = tk.DoubleVar(value=CAMERA_CONTRAST)
        self.camera_saturation_var = tk.DoubleVar(value=CAMERA_SATURATION)
        self.camera_tone_mapping_var = tk.StringVar(value=CAMERA_TONE_MAPPING)
        self._camera_slider_labels = {}
        self._camera_slider_rows = {}
        self._projection_animation_active = False
        self._projection_animation_update = False
        self._projection_animation_after_id = None
        self._projection_animation_start_time = 0.0
        self._projection_animation_start_value = 0.0
        self._projection_animation_duration = 4.0
        self.metallic_enabled_var = tk.BooleanVar(value=METALLIC_ENABLED)
        self.metallic_reflection_var = tk.DoubleVar(value=METALLIC_REFLECTION_STRENGTH)
        self.metallic_glossiness_var = tk.DoubleVar(value=METALLIC_GLOSSINESS)
        self.material_mode_var = tk.StringVar(value=MATERIAL_MODE)
        self.material_roughness_var = tk.DoubleVar(value=MATERIAL_ROUGHNESS)
        self.material_ior_var = tk.DoubleVar(value=MATERIAL_IOR)
        self.material_transmission_var = tk.DoubleVar(value=MATERIAL_TRANSMISSION)
        self.object_mode_var = tk.StringVar(value=OBJECT_MODE)
        self.scene_axis_display_var = tk.StringVar(value=SCENE_AXIS_DISPLAY)
        self.complex_graph_input_lines_var = tk.BooleanVar(value=COMPLEX_GRAPH_INPUT_LINES)
        self.complex_graph_line_detail_var = tk.DoubleVar(value=COMPLEX_GRAPH_LINE_DETAIL)
        self.fractal_type_var = tk.StringVar(value=FRACTAL_TYPE)
        self.quaternion_z0_vars = [tk.DoubleVar(value=v) for v in QUATERNION_Z0]
        self.quaternion_c_vars = [tk.DoubleVar(value=v) for v in QUATERNION_C]
        self._quaternion_value_labels = {"QUATERNION_Z0": [], "QUATERNION_C": []}
        self.geometry_radius_var = tk.DoubleVar(value=GEOMETRY_RADIUS)
        self.geometry_radius2_var = tk.DoubleVar(value=GEOMETRY_RADIUS_2)
        self.geometry_thickness_var = tk.DoubleVar(value=GEOMETRY_THICKNESS)
        self.menger_iterations_var = tk.IntVar(value=MENGER_ITERATIONS)
        self.scene_object_var = tk.StringVar()
        self.scene_object_type_var = tk.StringVar(value="Sphere")
        self.scene_object_name_var = tk.StringVar(value="")
        self.scene_position_vars = [tk.DoubleVar(value=0.0) for _ in range(4)]
        self.scene_radius_var = tk.DoubleVar(value=0.4)
        self.scene_radius2_var = tk.DoubleVar(value=0.35)
        self.scene_thickness_var = tk.DoubleVar(value=0.1)
        self.glass_path_steps_var = tk.DoubleVar(value=GLASS_PATH_STEPS)
        self.glass_iteration_cap_var = tk.DoubleVar(value=GLASS_ITERATION_CAP)
        self.multi_bounce_var = tk.BooleanVar(value=MULTI_BOUNCE_ENABLED)
        self.max_optical_bounces_var = tk.DoubleVar(value=MAX_OPTICAL_BOUNCES)
        self.smooth_escape_var = tk.BooleanVar(value=SMOOTH_ESCAPE_COLORING)
        self.distance_estimation_var = tk.BooleanVar(value=DISTANCE_ESTIMATION_ENABLED)
        self.distance_estimation_hit_threshold_var = tk.DoubleVar(value=DISTANCE_ESTIMATION_HIT_THRESHOLD)
        self.smooth_color_scale_var = tk.DoubleVar(value=SMOOTH_COLOR_SCALE)
        self.detail_scale_var = tk.DoubleVar(value=detail_scale_to_slider(DETAIL_SCALE))
        self.preview_traversal_var = tk.StringVar(value=PREVIEW_TRAVERSAL_MODE)
        self.floor_enabled_var = tk.BooleanVar(value=FLOOR_ENABLED)
        self.floor_height_var = tk.DoubleVar(value=FLOOR_HEIGHT)
        self.floor_material_var = tk.StringVar(value=FLOOR_MATERIAL_MODE)
        self.floor_roughness_var = tk.DoubleVar(value=FLOOR_ROUGHNESS)
        self.floor_reflection_var = tk.DoubleVar(value=FLOOR_REFLECTION_STRENGTH)
        self.floor_shadows_var = tk.BooleanVar(value=FLOOR_SHADOWS_ENABLED)
        self.floor_color = tuple(FLOOR_COLOR)
        self.scene_material_var = tk.StringVar(value="Global")
        self.scene_roughness_var = tk.DoubleVar(value=0.18)
        self.scene_reflection_var = tk.DoubleVar(value=1.7)
        self.scene_ior_var = tk.DoubleVar(value=1.46)
        self.scene_transmission_var = tk.DoubleVar(value=0.78)
        self.scene_color = (0.95, 0.32, 0.18)
        self.selected_color = tuple(CUSTOM_COLOR)
        self.color_channel_vars = [tk.DoubleVar(value=c) for c in self.selected_color]
        self.light_position_vars = [tk.DoubleVar(value=v) for v in create_light_position()]
        self.material_preset_var = tk.StringVar(value="Custom")
        self._applying_preset = False
        self.bookmark_name_var = tk.StringVar()
        self.bookmark_notes_var = tk.StringVar()
        self.bookmark_var = tk.StringVar()
        self._bookmarks: list[dict] = []

        self.wheel_size = 184
        self._wheel_image = make_color_wheel(self.wheel_size)
        self._wheel_photo = ImageTk.PhotoImage(self._wheel_image, master=self.window)
        self._wheel_canvas = None
        self._color_swatch = None
        self._metallic_strength_label = None
        self._metallic_glossiness_label = None
        self._detail_scale_label = None
        self._roughness_label = None
        self._ior_label = None
        self._smooth_scale_label = None
        self._setting_rows: dict[str, ttk.Frame] = {}
        self._setting_section_for_name: dict[str, str] = {}
        self._section_matching: dict[str, list[str]] = {}
        self.search_var = tk.StringVar()
        self.export_cancel_requested = False
        self.export_in_progress = False
        self.benchmark_requested = False
        self.export_profile_name_var = tk.StringVar(value="High quality PNG")
        self.export_profile_var = tk.StringVar(value="High quality PNG")
        self.screenshot_relative_resolution_var = tk.BooleanVar(value=SCREENSHOT_RELATIVE_RESOLUTION_ENABLED)
        self._light_value_labels: list[ttk.Label] = []
        self._scroll_canvas = None
        self._wheel_bindings = []
        self._collapsible_sections: dict[str, dict[str, object]] = {}
        self._filter_after_id = None
        self._scroll_child_order = []
        self._last_filter_query = ""
        self._presearch_expansion_states = {}

        self._build_ui()
        self._install_mousewheel_bindings()
        self._refresh_bookmark_list()
        self.window.withdraw()

    # ----- UI construction and scrolling ---------------------------------

    def _install_mousewheel_bindings(self):
        for sequence in ("<MouseWheel>", "<Button-4>", "<Button-5>"):
            binding_id = self.root.bind_all(sequence, self._on_mousewheel, add="+")
            self._wheel_bindings.append((sequence, binding_id))

    def _on_mousewheel(self, event):
        if (
            self.window.state() == "withdrawn"
            or self._scroll_canvas is None
            or not self._scroll_canvas.winfo_ismapped()
        ):
            return None

        left = self._scroll_canvas.winfo_rootx()
        top = self._scroll_canvas.winfo_rooty()
        right = left + self._scroll_canvas.winfo_width()
        bottom = top + self._scroll_canvas.winfo_height()
        if not (left <= event.x_root <= right and top <= event.y_root <= bottom):
            return None

        if getattr(event, "num", None) == 4:
            units = -3
        elif getattr(event, "num", None) == 5:
            units = 3
        else:
            delta = getattr(event, "delta", 0)
            if delta == 0:
                return None
            # Windows commonly reports +/-120 per wheel notch; three canvas
            # units per notch feel responsive without skipping whole sections.
            scaled = int(round(-delta / 40.0))
            if scaled == 0:
                scaled = -1 if delta > 0 else 1
            units = max(-9, min(9, scaled))
        self._scroll_canvas.yview_scroll(units, "units")
        return "break"

    def _build_ui(self):
        outer = ttk.Frame(self.window, padding=12)
        outer.pack(fill="both", expand=True)
        ttk.Label(outer, text="Renderer Settings", font=("Arial", 16, "bold")).pack(anchor="w")
        # Render-target and scene-visualization controls live in a compact,
        # collapsible section so they do not increase the panel's initial height.
        target_section = self._create_collapsible_section(
            outer, "Render target & scene display", expanded=False)
        self._build_render_target_selector(target_section)
        ttk.Label(
            outer,
            text=(
                "Material, tint, fractal detail, and light position update as you adjust them. "
                "Only controls relevant to the current render target and material are shown. "
                "Click Apply to commit the remaining numeric settings."
            ),
            wraplength=480,
        ).pack(anchor="w", pady=(5, 10))

        search_row = ttk.Frame(outer)
        search_row.pack(fill="x", pady=(0, 6))
        ttk.Label(search_row, text="Search settings").pack(side="left", padx=(0, 8))
        search_entry = ttk.Entry(search_row, textvariable=self.search_var)
        search_entry.pack(side="left", fill="x", expand=True)
        ttk.Button(search_row, text="Clear", command=lambda: self.search_var.set("")).pack(side="left", padx=(5, 0))
        self.search_var.trace_add("write", self._schedule_filter_settings)

        # The settings themselves scroll; the action row and bookmark tools stay
        # anchored at the bottom so they remain easy to find in a long panel.
        body = ttk.Frame(outer)
        body.pack(fill="both", expand=True)
        self._scroll_canvas = tk.Canvas(body, highlightthickness=0, borderwidth=0)
        scrollbar = ttk.Scrollbar(body, orient="vertical", command=self._scroll_canvas.yview)
        self._scroll_frame = ttk.Frame(self._scroll_canvas)
        self._scroll_frame.bind(
            "<Configure>",
            lambda _event: self._scroll_canvas.configure(scrollregion=self._scroll_canvas.bbox("all")),
        )
        canvas_window = self._scroll_canvas.create_window((0, 0), window=self._scroll_frame, anchor="nw")
        self._scroll_canvas.configure(yscrollcommand=scrollbar.set)
        self._scroll_canvas.bind(
            "<Configure>",
            lambda event: self._scroll_canvas.itemconfigure(canvas_window, width=event.width),
        )
        self._scroll_canvas.pack(side="left", fill="both", expand=True)
        scrollbar.pack(side="right", fill="y")

        collapsed_on_open = set(SETTING_SECTIONS)
        for section, names in SETTING_SECTIONS.items():
            section_body = self._create_collapsible_section(
                self._scroll_frame,
                section,
                expanded=section not in collapsed_on_open,
            )
            for name in names:
                row = ttk.Frame(section_body)
                row.pack(fill="x", pady=3)
                self._setting_rows[name] = row
                self._setting_section_for_name[name] = section
                self._section_matching.setdefault(section, []).append(name)
                display_name = "Bounding sphere radius (world units)" if name == "BOUND_RADIUS" else name
                ttk.Label(row, text=display_name, width=27).pack(side="left")
                entry = ttk.Entry(row, width=15)
                entry.insert(0, str(globals()[name]))
                entry.pack(side="right", fill="x", expand=True)
                self.entries[name] = entry
            if section == "High-resolution screenshots":
                ttk.Checkbutton(
                    section_body,
                    text="Relative resolution (scale the current window size)",
                    variable=self.screenshot_relative_resolution_var,
                    command=self._on_screenshot_resolution_mode_change,
                ).pack(anchor="w", pady=(5, 2))
                ttk.Label(
                    section_body,
                    text=("Enabled: one Relative scale multiplies the live window width and height. "
                          "Disabled: explicit width/height are used and the complete live view is "
                          "centered inside the output image without cropping."),
                    wraplength=440,
                ).pack(anchor="w", pady=(0, 4))
            if section == "Scene bounds":
                ttk.Label(
                    section_body,
                    text=("Controls the conservative spherical ray limit. Too small can clip the fractal or test object. "
                          "Multi-object scenes use this as their minimum clip radius and expand it to contain objects."),
                    wraplength=440,
                ).pack(anchor="w", pady=(0, 4))

        self._build_preview_quality_controls(self._scroll_frame)
        self._build_projection_controls(self._scroll_frame)
        self._build_camera_lens_controls(self._scroll_frame)
        self._build_geometry_controls(self._scroll_frame)
        self._build_appearance_controls(self._scroll_frame)
        self._build_floor_controls(self._scroll_frame)
        self._build_world_interaction_controls(self._scroll_frame)
        self._build_light_controls(self._scroll_frame)
        self._build_profile_controls(self._scroll_frame)

        ttk.Label(outer, textvariable=self.status, wraplength=480).pack(anchor="w", pady=(8, 4))
        self._compile_frame = ttk.Frame(outer)
        self._compile_label = ttk.Label(self._compile_frame, text="Shader compilation idle", width=58, anchor="w")
        self._compile_label.pack(fill="x")
        self._compile_bar = ttk.Progressbar(self._compile_frame, mode="indeterminate", maximum=100)
        self._compile_bar.pack(fill="x", pady=(2, 0))
        self._compile_frame.pack_forget()
        buttons = ttk.Frame(outer)
        buttons.pack(fill="x", pady=(0, 7))
        ttk.Button(buttons, text="Apply", command=self.apply).pack(side="left", padx=(0, 6))
        ttk.Button(buttons, text="Reset defaults", command=self.reset_defaults).pack(side="left", padx=6)
        ttk.Button(buttons, text="Cancel export", command=self.cancel_export).pack(side="left", padx=6)
        ttk.Button(buttons, text="Benchmark shading", command=self.request_benchmark).pack(side="left", padx=6)
        ttk.Button(buttons, text="Close", command=self.hide).pack(side="right")

        # Bookmark creation and management are deliberately below Apply and
        # are separate actions; applying settings never creates a bookmark.
        self._build_bookmark_controls(outer)
        # Keep canonical order so hide/show during search/context changes does
        # not move a section to the bottom of the scrolling panel.
        self._scroll_child_order = list(self._scroll_frame.winfo_children())

    def _create_collapsible_section(self, parent, title: str, *, expanded: bool = True):
        """Create a section with a clickable header and hideable content."""
        container = ttk.Frame(parent)
        container.pack(fill="x", expand=True, pady=4)

        header = ttk.Button(
            container,
            text="",
            command=lambda section_title=title: self._toggle_collapsible_section(section_title),
        )
        header.pack(fill="x")
        ttk.Separator(container, orient="horizontal").pack(fill="x", pady=(2, 0))

        content = ttk.Frame(container, padding=(8, 5, 8, 7))
        section = {"container": container, "header": header, "content": content, "expanded": expanded}
        self._collapsible_sections[title] = section
        self._set_collapsible_section_state(title, expanded)
        return content

    def _set_collapsible_section_state(self, title: str, expanded: bool):
        section = self._collapsible_sections[title]
        section["expanded"] = expanded
        header = section["header"]
        content = section["content"]
        header.configure(text=f"{'−' if expanded else '+'}  {title}")
        if expanded:
            content.pack(fill="x", expand=True)
        else:
            content.pack_forget()

    def _toggle_collapsible_section(self, title: str):
        section = self._collapsible_sections[title]
        self._set_collapsible_section_state(title, not bool(section["expanded"]))

    def _build_render_target_selector(self, parent):
        """Keep the render target fixed at the very top of Settings."""
        frame = ttk.LabelFrame(parent, text="Render target", padding=(7, 5))
        frame.pack(fill="x", pady=(0, 6))
        row = ttk.Frame(frame)
        row.pack(fill="x")
        ttk.Label(row, text="Object / scene", width=22).pack(side="left")
        self.object_mode_combo = ttk.Combobox(
            row, textvariable=self.object_mode_var,
            values=("Fractal", "4D Sphere", "4D Cube", "Clifford Torus", "Menger Sponge", "Multi-Object Scene", "Complex Function Graph"),
            state="readonly", width=22,
        )
        self.object_mode_combo.pack(side="left", fill="x", expand=True)
        self.object_mode_combo.bind("<<ComboboxSelected>>", self._on_object_mode_change)
        display_group = self._create_collapsible_section(frame, "Coordinate reference overlay", expanded=False)
        axis_row = ttk.Frame(display_group); axis_row.pack(fill="x", pady=(2, 1))
        ttk.Label(axis_row, text="Coordinate axes", width=22).pack(side="left")
        axis_combo = ttk.Combobox(axis_row, textvariable=self.scene_axis_display_var,
                                  values=SCENE_AXIS_DISPLAY_MODES, state="readonly", width=22)
        axis_combo.pack(side="left", fill="x", expand=True)
        axis_combo.bind("<<ComboboxSelected>>", self._on_scene_axis_display_change)
        self.ghost_overlay_var = tk.BooleanVar(value=GHOST_OVERLAY_ENABLED)
        ttk.Checkbutton(display_group, text="Render ghost rays along the missing 4D direction",
                        variable=self.ghost_overlay_var, command=self._on_ghost_overlay_change).pack(anchor="w", pady=(4, 1))
        ttk.Label(display_group, text="Ghost opacity / falloff strength").pack(anchor="w")
        self.ghost_overlay_strength_var = tk.DoubleVar(value=GHOST_OVERLAY_STRENGTH)
        self.ghost_overlay_strength_scale = ttk.Scale(display_group, from_=0.0, to=1.0,
            variable=self.ghost_overlay_strength_var, command=self._on_ghost_overlay_strength_change)
        self.ghost_overlay_strength_scale.pack(fill="x")
        if not GHOST_OVERLAY_ENABLED:
            self.ghost_overlay_strength_scale.pack_forget()
        self.ghost_overlay_angle_var = tk.DoubleVar(value=GHOST_OVERLAY_ANGLE)
        self.ghost_overlay_angle_row = ttk.Frame(display_group)
        self.ghost_overlay_angle_row.pack(fill="x", pady=(3, 1))
        ttk.Label(self.ghost_overlay_angle_row, text="Ghost angle (degrees)", width=22).pack(side="left")
        self.ghost_overlay_angle_label = ttk.Label(self.ghost_overlay_angle_row, text=f"{GHOST_OVERLAY_ANGLE:.1f}°")
        self.ghost_overlay_angle_label.pack(side="right")
        self.ghost_overlay_angle_scale = ttk.Scale(self.ghost_overlay_angle_row, from_=0.0, to=90.0,
            variable=self.ghost_overlay_angle_var, command=self._on_ghost_overlay_angle_change)
        self.ghost_overlay_angle_scale.pack(side="left", fill="x", expand=True)
        self.ghost_overlay_ray_count_var = tk.IntVar(value=GHOST_OVERLAY_RAY_COUNT)
        self.ghost_overlay_ray_count_row = ttk.Frame(display_group)
        self.ghost_overlay_ray_count_row.pack(fill="x", pady=(1, 2))
        ttk.Label(self.ghost_overlay_ray_count_row, text="Rays per direction", width=22).pack(side="left")
        self.ghost_overlay_ray_count_label = ttk.Label(self.ghost_overlay_ray_count_row, text=str(GHOST_OVERLAY_RAY_COUNT))
        self.ghost_overlay_ray_count_label.pack(side="right")
        self.ghost_overlay_ray_count_scale = ttk.Scale(self.ghost_overlay_ray_count_row, from_=1, to=32,
            variable=self.ghost_overlay_ray_count_var, command=self._on_ghost_overlay_ray_count_change)
        self.ghost_overlay_ray_count_scale.pack(side="left", fill="x", expand=True)
        if not GHOST_OVERLAY_ENABLED:
            self.ghost_overlay_angle_row.pack_forget()
            self.ghost_overlay_ray_count_row.pack_forget()
        graph_frame = ttk.LabelFrame(frame, text="Complex function C → C", padding=6)
        self._complex_graph_controls = graph_frame
        expression_row = ttk.Frame(graph_frame); expression_row.pack(fill="x", pady=2)
        ttk.Label(expression_row, text="f(z) =", width=7).pack(side="left")
        self.complex_function_var = tk.StringVar(value=COMPLEX_FUNCTION_EXPRESSION)
        self.complex_function_entry = ttk.Entry(expression_row, textvariable=self.complex_function_var)
        self.complex_function_entry.pack(side="left", fill="x", expand=True)
        ttk.Button(expression_row, text="Apply function", command=self._apply_complex_graph_function).pack(side="left", padx=(5, 0))
        lines_row = ttk.Frame(graph_frame); lines_row.pack(fill="x", pady=(4, 1))
        ttk.Checkbutton(lines_row, text="Show input C grid lines on graph surface",
                        variable=self.complex_graph_input_lines_var,
                        command=self._on_complex_graph_lines_change).pack(side="left")
        detail_row = ttk.Frame(graph_frame); detail_row.pack(fill="x", pady=1)
        self.complex_graph_line_detail_row = detail_row
        ttk.Label(detail_row, text="Line detail", width=22).pack(side="left")
        self.complex_graph_line_detail_label = ttk.Label(detail_row, text=f"{COMPLEX_GRAPH_LINE_DETAIL:.1f}")
        self.complex_graph_line_detail_label.pack(side="right")
        self.complex_graph_line_detail_scale = ttk.Scale(
            detail_row, from_=1.0, to=30.0, variable=self.complex_graph_line_detail_var,
            command=self._on_complex_graph_line_detail_change)
        self.complex_graph_line_detail_scale.pack(side="left", fill="x", expand=True)
        if not COMPLEX_GRAPH_INPUT_LINES:
            detail_row.pack_forget()
        ttk.Label(graph_frame,
            text="Variables: z = x + i·y, with x and y also available separately. Constants: e and pi. Supports +, −, *, /, ^ and exp, log, arg, sin, cos, tan, sqrt. Adjacent terms imply multiplication. The graph has no scene bounding sphere; the camera's maximum ray distance still limits traversal. Grid lines follow constant real/imaginary input coordinates across the function surface.",
            wraplength=460).pack(anchor="w", pady=(3, 0))
        ttk.Label(
            frame,
            text="Only settings relevant to this render target and the selected material are shown below.",
            wraplength=470,
        ).pack(anchor="w", pady=(3, 0))

    def _apply_complex_graph_function(self):
        global COMPLEX_FUNCTION_EXPRESSION, COMPLEX_GRAPH_GLSL_BODY, OBJECT_MODE
        expression = self.complex_function_var.get().strip()
        try:
            generated_body = compile_complex_graph_expression(expression)
        except (ValueError, OverflowError) as error:
            messagebox.showerror("Invalid complex function", str(error), parent=self.window)
            return
        COMPLEX_FUNCTION_EXPRESSION = expression
        COMPLEX_GRAPH_GLSL_BODY = generated_body
        OBJECT_MODE = "Complex Function Graph"
        self.object_mode_var.set(OBJECT_MODE)
        self._publish_live_geometry()
        self._update_contextual_controls()
        self.settings_changed = True
        self.status.set("Complex function validated. Compiling the new graph shader on the next render update.")

    def _on_scene_axis_display_change(self, _event=None):
        global SCENE_AXIS_DISPLAY
        selected = self.scene_axis_display_var.get()
        if selected not in SCENE_AXIS_DISPLAY_IDS:
            selected = "Off"
            self.scene_axis_display_var.set(selected)
        SCENE_AXIS_DISPLAY = selected
        self.settings_changed = True
        self.status.set(f"Coordinate reference display: {selected}.")

    def _on_complex_graph_lines_change(self):
        global COMPLEX_GRAPH_INPUT_LINES
        COMPLEX_GRAPH_INPUT_LINES = bool(self.complex_graph_input_lines_var.get())
        if hasattr(self, "complex_graph_line_detail_row"):
            if COMPLEX_GRAPH_INPUT_LINES:
                self.complex_graph_line_detail_row.pack(fill="x", pady=1)
            else:
                self.complex_graph_line_detail_row.pack_forget()
        self.settings_changed = True
        self.status.set("Complex graph input-coordinate lines updated.")

    def _on_complex_graph_line_detail_change(self, value=None):
        global COMPLEX_GRAPH_LINE_DETAIL
        try:
            COMPLEX_GRAPH_LINE_DETAIL = float(value if value is not None else self.complex_graph_line_detail_var.get())
        except (TypeError, ValueError):
            return
        COMPLEX_GRAPH_LINE_DETAIL = min(30.0, max(1.0, COMPLEX_GRAPH_LINE_DETAIL))
        if hasattr(self, "complex_graph_line_detail_label"):
            self.complex_graph_line_detail_label.configure(text=f"{COMPLEX_GRAPH_LINE_DETAIL:.1f}")
        self.settings_changed = True

    def _on_ghost_overlay_change(self):
        global GHOST_OVERLAY_ENABLED
        GHOST_OVERLAY_ENABLED = bool(self.ghost_overlay_var.get())
        controls = (self.ghost_overlay_strength_scale, self.ghost_overlay_angle_row, self.ghost_overlay_ray_count_row)
        if GHOST_OVERLAY_ENABLED:
            self.ghost_overlay_strength_scale.pack(fill="x")
            self.ghost_overlay_angle_row.pack(fill="x", pady=(3, 1))
            self.ghost_overlay_ray_count_row.pack(fill="x", pady=(1, 2))
        else:
            for control in controls:
                control.pack_forget()
        self.settings_changed = True
        self.status.set("4D missing-direction ghost overlay " + ("enabled." if GHOST_OVERLAY_ENABLED else "disabled."))

    def _on_ghost_overlay_strength_change(self, value=None):
        global GHOST_OVERLAY_STRENGTH
        try:
            GHOST_OVERLAY_STRENGTH = float(value if value is not None else self.ghost_overlay_strength_var.get())
        except (TypeError, ValueError):
            return
        GHOST_OVERLAY_STRENGTH = min(1.0, max(0.0, GHOST_OVERLAY_STRENGTH))
        self.settings_changed = True

    def _on_ghost_overlay_angle_change(self, value=None):
        global GHOST_OVERLAY_ANGLE
        try:
            GHOST_OVERLAY_ANGLE = float(value if value is not None else self.ghost_overlay_angle_var.get())
        except (TypeError, ValueError):
            return
        GHOST_OVERLAY_ANGLE = min(90.0, max(1.0, GHOST_OVERLAY_ANGLE))
        if hasattr(self, "ghost_overlay_angle_label"):
            self.ghost_overlay_angle_label.configure(text=f"{GHOST_OVERLAY_ANGLE:.1f}°")
        self.settings_changed = True

    def _on_ghost_overlay_ray_count_change(self, value=None):
        global GHOST_OVERLAY_RAY_COUNT
        try:
            GHOST_OVERLAY_RAY_COUNT = int(round(float(value if value is not None else self.ghost_overlay_ray_count_var.get())))
        except (TypeError, ValueError):
            return
        GHOST_OVERLAY_RAY_COUNT = min(32, max(1, GHOST_OVERLAY_RAY_COUNT))
        if hasattr(self, "ghost_overlay_ray_count_var"):
            self.ghost_overlay_ray_count_var.set(GHOST_OVERLAY_RAY_COUNT)
        if hasattr(self, "ghost_overlay_ray_count_label"):
            self.ghost_overlay_ray_count_label.configure(text=str(GHOST_OVERLAY_RAY_COUNT))
        self.settings_changed = True

    def _on_surface_glow_change(self, value=None):
        global SURFACE_GLOW
        try:
            SURFACE_GLOW = float(value if value is not None else self.surface_glow_var.get())
        except (TypeError, ValueError):
            return
        SURFACE_GLOW = min(1.0, max(0.0, SURFACE_GLOW))
        self.settings_changed = True

    def _build_preview_quality_controls(self, parent):
        group = self._create_collapsible_section(parent, "Quick preview traversal", expanded=False)
        row = ttk.Frame(group); row.pack(fill="x", pady=2)
        ttk.Label(row, text="Preview trade-off", width=22).pack(side="left")
        combo = ttk.Combobox(row, textvariable=self.preview_traversal_var,
                             values=PREVIEW_TRAVERSAL_MODES, state="readonly", width=25)
        combo.pack(side="left", fill="x", expand=True)
        combo.bind("<<ComboboxSelected>>", self._on_preview_mode_change)
        ttk.Label(group, text="Larger steps keeps the ray's full range but samples it more coarsely. Limit length preserves step spacing and stops the preview ray earlier. Final quality and exports use the full range.", wraplength=440).pack(anchor="w", pady=(3, 0))

    def _on_preview_mode_change(self, _event=None):
        global PREVIEW_TRAVERSAL_MODE
        selected = self.preview_traversal_var.get()
        PREVIEW_TRAVERSAL_MODE = selected if selected in PREVIEW_TRAVERSAL_MODES else PREVIEW_TRAVERSAL_MODES[0]
        self.settings_changed = True

    def _build_floor_controls(self, parent):
        group = self._create_collapsible_section(parent, "World floor", expanded=False)
        self._floor_enabled_check = ttk.Checkbutton(group, text="Enable floor plane below the scene", variable=self.floor_enabled_var,
                        command=self._publish_floor_settings)
        self._floor_enabled_check.pack(anchor="w", pady=2)
        self._floor_shadows_checkbutton = ttk.Checkbutton(
            group, text="Cast shadows onto the floor", variable=self.floor_shadows_var,
            command=self._publish_floor_settings)
        self._floor_shadows_checkbutton.pack(anchor="w", pady=(0, 3))
        height_row = ttk.Frame(group); height_row.pack(fill="x", pady=2)
        self._floor_height_row = height_row
        ttk.Label(height_row, text="Floor height (world Y)", width=22).pack(side="left")
        ttk.Scale(height_row, from_=-3.0, to=0.5, variable=self.floor_height_var,
                  command=lambda _v: self._publish_floor_settings()).pack(side="left", fill="x", expand=True, padx=(4, 7))
        self._floor_height_label = ttk.Label(height_row, width=6, anchor="e"); self._floor_height_label.pack(side="right")
        material_row = ttk.Frame(group); material_row.pack(fill="x", pady=2)
        self._floor_material_row = material_row
        ttk.Label(material_row, text="Floor material", width=22).pack(side="left")
        floor_combo = ttk.Combobox(material_row, textvariable=self.floor_material_var,
                                   values=("Standard", "Metallic", "Mirror"), state="readonly", width=16)
        floor_combo.pack(side="left", fill="x", expand=True)
        floor_combo.bind("<<ComboboxSelected>>", lambda _event: self._publish_floor_settings())
        color_row = ttk.Frame(group); color_row.pack(fill="x", pady=2)
        self._floor_color_row = color_row
        ttk.Label(color_row, text="Independent floor color", width=22).pack(side="left")
        self._floor_color_swatch = tk.Label(color_row, text="", width=8, relief="groove"); self._floor_color_swatch.pack(side="left", padx=(0, 6))
        ttk.Button(color_row, text="Choose floor color…", command=self._choose_floor_color).pack(side="left")
        self._floor_roughness_row = self._make_floor_slider(group, "Roughness", self.floor_roughness_var, 0.0, 1.0)
        self._floor_strength_row = self._make_floor_slider(group, "Reflection strength", self.floor_reflection_var, 0.0, 3.0)
        self._floor_description_label = ttk.Label(group, text="The floor is a 4D hyperplane at constant Y, visible only from above. It can be hit by primary, reflected and transmitted rays even beyond the object's clipping sphere.", wraplength=440)
        self._floor_description_label.pack(anchor="w", pady=(3, 0))
        self._update_floor_controls()

    def _make_floor_slider(self, parent, label, variable, minimum, maximum):
        row = ttk.Frame(parent); row.pack(fill="x", pady=1)
        ttk.Label(row, text=label, width=22).pack(side="left")
        ttk.Scale(row, from_=minimum, to=maximum, variable=variable,
                  command=lambda _v: self._publish_floor_settings()).pack(side="left", fill="x", expand=True, padx=(4, 7))
        label_widget = ttk.Label(row, width=6, anchor="e"); label_widget.pack(side="right")
        row.value_label = label_widget
        return row

    def _update_floor_controls(self):
        if hasattr(self, "_floor_height_label"):
            self._floor_height_label.configure(text=f"{self.floor_height_var.get():.2f}")
            self._floor_color_swatch.configure(bg=color_to_hex(self.floor_color))
            floor_enabled = bool(self.floor_enabled_var.get())
            reflective = floor_enabled and self.floor_material_var.get() in ("Metallic", "Mirror")
            for row in (self._floor_height_row, self._floor_material_row, self._floor_color_row):
                if floor_enabled:
                    if not row.winfo_manager():
                        row.pack(before=self._floor_description_label, fill="x", pady=2)
                elif row.winfo_manager():
                    row.pack_forget()
            if reflective:
                if not self._floor_roughness_row.winfo_manager():
                    self._floor_roughness_row.pack(before=self._floor_description_label, fill="x", pady=1)
                if not self._floor_strength_row.winfo_manager():
                    self._floor_strength_row.pack(before=self._floor_description_label, fill="x", pady=1)
            else:
                self._floor_roughness_row.pack_forget()
                self._floor_strength_row.pack_forget()
            self._floor_roughness_row.value_label.configure(text=f"{self.floor_roughness_var.get():.2f}")
            self._floor_strength_row.value_label.configure(text=f"{self.floor_reflection_var.get():.2f}")
            if hasattr(self, "_floor_shadows_checkbutton"):
                if floor_enabled and not self._floor_shadows_checkbutton.winfo_manager():
                    self._floor_shadows_checkbutton.pack(before=self._floor_height_row, anchor="w", pady=(0, 3))
                elif not floor_enabled and self._floor_shadows_checkbutton.winfo_manager():
                    self._floor_shadows_checkbutton.pack_forget()

    def _choose_floor_color(self):
        rgb, _hex = colorchooser.askcolor(color=color_to_hex(self.floor_color), parent=self.window, title="Choose floor color")
        if rgb is not None:
            self.floor_color = tuple(float(channel) / 255.0 for channel in rgb)
            self._publish_floor_settings()

    def _publish_floor_settings(self):
        global FLOOR_ENABLED, FLOOR_HEIGHT, FLOOR_COLOR, FLOOR_MATERIAL_MODE, FLOOR_ROUGHNESS, FLOOR_REFLECTION_STRENGTH, FLOOR_SHADOWS_ENABLED
        FLOOR_ENABLED = bool(self.floor_enabled_var.get())
        FLOOR_HEIGHT = max(-3.0, min(0.5, float(self.floor_height_var.get())))
        FLOOR_COLOR = tuple(max(0.0, min(1.0, float(c))) for c in self.floor_color)
        mode = self.floor_material_var.get()
        FLOOR_MATERIAL_MODE = mode if mode in FLOOR_MATERIAL_MODE_IDS else "Standard"
        FLOOR_ROUGHNESS = max(0.0, min(1.0, float(self.floor_roughness_var.get())))
        FLOOR_REFLECTION_STRENGTH = max(0.0, min(3.0, float(self.floor_reflection_var.get())))
        FLOOR_SHADOWS_ENABLED = bool(self.floor_shadows_var.get())
        self._update_floor_controls()
        self._refresh_world_interaction_controls()
        self.settings_changed = True

    def set_compile_progress(self, message: str, active: bool = True):
        """Show compile/link progress without restarting the indicator every frame."""
        if not hasattr(self, "_compile_label"):
            return
        self._compile_label.configure(text=message)
        was_active = bool(getattr(self, "_compile_active", False))
        if active and not was_active:
            self._compile_frame.pack(fill="x", pady=(2, 4), before=self._compile_frame.master.winfo_children()[-1])
            try:
                self._compile_bar.start(12)
            except tk.TclError:
                pass
        elif not active and was_active:
            try:
                self._compile_bar.stop()
            except tk.TclError:
                pass
            self._compile_frame.pack_forget()
        self._compile_active = active

    def _build_projection_controls(self, parent):
        """Select the primary-ray projection used for the current view."""
        group = self._create_collapsible_section(parent, "Camera projection", expanded=False)
        ttk.Label(
            group,
            text=(
                "Perspective projection is the original pinhole camera. Orthographic, isometric, "
                "and oblique are parallel-projection variants; curvilinear uses a fisheye-style angular "
                "mapping; reverse perspective is an artistic converging-ray approximation. "
                "These modes change primary camera rays, not reflection/refraction rays."
            ),
            wraplength=440,
        ).pack(anchor="w", pady=(0, 5))
        row = ttk.Frame(group)
        row.pack(fill="x", pady=2)
        ttk.Label(row, text="Projection", width=22).pack(side="left")
        combo = ttk.Combobox(
            row,
            textvariable=self.projection_mode_var,
            values=tuple(PROJECTION_MODE_IDS),
            state="readonly",
            width=36,
        )
        combo.pack(side="right", fill="x", expand=True)
        combo.bind("<<ComboboxSelected>>", self._on_projection_change)

        self._projection_morph_frame = ttk.LabelFrame(
            group, text="Continuous projection morph", padding=6
        )
        ttk.Label(
            self._projection_morph_frame,
            text=(
                "Morph 0 = perspective, 1 = parallel, 2 = reverse perspective. "
                "Camera-ray origins and directions blend continuously; this is a projection morph, not physical scene movement."
            ),
            wraplength=430,
        ).pack(anchor="w", pady=(0, 4))
        morph_row = ttk.Frame(self._projection_morph_frame)
        morph_row.pack(fill="x", pady=2)
        ttk.Label(morph_row, text="Morph amount", width=22).pack(side="left")
        ttk.Scale(
            morph_row, from_=0.0, to=2.0, variable=self.projection_morph_var,
            command=self._on_projection_morph_change,
        ).pack(side="left", fill="x", expand=True, padx=(4, 7))
        ttk.Label(self._projection_morph_frame, textvariable=self.projection_morph_label_var).pack(anchor="e")
        self._projection_animation_button = ttk.Button(
            self._projection_morph_frame, text="Play transition to reverse perspective",
            command=self._play_projection_morph,
        )
        self._projection_animation_button.pack(anchor="w", pady=(4, 0))
        self._update_projection_morph_controls()

    def _bind_camera_double_click_reset(self, widget, setting_key):
        """Double-clicking a camera control restores that control's factory default."""
        try:
            widget.bind(
                "<Double-Button-1>",
                lambda _event, key=setting_key: self._reset_camera_setting(key),
                add="+",
            )
        except tk.TclError:
            pass

    def _reset_camera_setting(self, setting_key):
        """Restore one camera/lens value without resetting unrelated settings."""
        global CAMERA_FOCUS_POINT, PROJECTION_MODE, PROJECTION_MORPH
        variable_by_key = {
            "PROJECTION_MODE": self.projection_mode_var,
            "PROJECTION_MORPH": self.projection_morph_var,
            "CAMERA_DOF_ENABLED": self.camera_dof_enabled_var,
            "CAMERA_AUTOFOCUS_ENABLED": self.camera_autofocus_var,
            "CAMERA_ZOOM": self.camera_zoom_var,
            "CAMERA_FOCUS_DISTANCE": self.camera_focus_distance_var,
            "CAMERA_APERTURE_RADIUS": self.camera_aperture_radius_var,
            "CAMERA_DOF_SAMPLES": self.camera_dof_samples_var,
            "CAMERA_LENS_DISTORTION": self.camera_lens_distortion_var,
            "CAMERA_VIGNETTE": self.camera_vignette_var,
            "CAMERA_CHROMATIC_ABERRATION": self.camera_chromatic_aberration_var,
            "CAMERA_EXPOSURE_EV": self.camera_exposure_var,
            "CAMERA_CONTRAST": self.camera_contrast_var,
            "CAMERA_SATURATION": self.camera_saturation_var,
            "CAMERA_TONE_MAPPING": self.camera_tone_mapping_var,
        }
        if setting_key not in DEFAULT_APPEARANCE:
            return "break"
        default_value = deepcopy(DEFAULT_APPEARANCE[setting_key])
        if setting_key == "CAMERA_FOCUS_POINT":
            CAMERA_FOCUS_POINT = tuple(float(v) for v in default_value)
            self.focus_point_readout_var.set(
                f"Focus point: {CAMERA_FOCUS_POINT[0]:.2f}, {CAMERA_FOCUS_POINT[1]:.2f}"
            )
        elif setting_key in variable_by_key:
            variable_by_key[setting_key].set(
                str(default_value) if setting_key == "CAMERA_DOF_SAMPLES" else default_value
            )
            if setting_key == "PROJECTION_MODE":
                PROJECTION_MODE = str(default_value)
                self._on_projection_change()
            elif setting_key == "PROJECTION_MORPH":
                PROJECTION_MORPH = float(default_value)
                self._publish_projection_morph(PROJECTION_MORPH)
        else:
            return "break"
        self._publish_camera_lens_settings()
        self._update_camera_lens_labels()
        self._update_projection_morph_controls()
        return "break"

    def _make_camera_slider(self, parent, label, variable, minimum, maximum,
                            value_format="{:.3f}", setting_key=None):
        row = ttk.Frame(parent)
        row.pack(fill="x", pady=2)
        label_widget = ttk.Label(row, text=label, width=25)
        label_widget.pack(side="left")
        scale = ttk.Scale(row, from_=minimum, to=maximum, variable=variable,
                          command=self._publish_camera_lens_settings)
        scale.pack(side="left", fill="x", expand=True, padx=(4, 7))
        value_label = ttk.Label(row, width=7, anchor="e")
        value_label.pack(side="right")
        self._camera_slider_labels[label] = (value_label, value_format, variable)
        if setting_key:
            self._camera_slider_rows[setting_key] = row
            self._bind_camera_double_click_reset(scale, setting_key)
            self._bind_camera_double_click_reset(label_widget, setting_key)
            self._bind_camera_double_click_reset(value_label, setting_key)
        return row

    def _build_camera_lens_controls(self, parent):
        """Physical-ish lens sampling and inexpensive camera post effects."""
        group = self._create_collapsible_section(parent, "Camera & lens", expanded=False)
        ttk.Label(
            group,
            text=("Depth of field samples a disk-shaped aperture and aims each ray at a shared focus plane. "
                  "More samples improve bokeh at additional cost. On high-resolution exports, all camera "
                  "filters are applied once to the fully assembled image to avoid tile seams."),
            wraplength=440,
        ).pack(anchor="w", pady=(0, 5))
        dof_check = ttk.Checkbutton(group, text="Enable depth of field", variable=self.camera_dof_enabled_var,
                                    command=self._publish_camera_lens_settings)
        dof_check.pack(anchor="w", pady=2)
        self._camera_dof_check = dof_check
        self._bind_camera_double_click_reset(dof_check, "CAMERA_DOF_ENABLED")
        autofocus_check = ttk.Checkbutton(group, text="Autofocus at selected screen point", variable=self.camera_autofocus_var,
                                          command=self._publish_camera_lens_settings)
        autofocus_check.pack(anchor="w", pady=2)
        self._camera_autofocus_check = autofocus_check
        self._bind_camera_double_click_reset(autofocus_check, "CAMERA_AUTOFOCUS_ENABLED")
        pick_focus_button = ttk.Button(group, text="Pick focus point in render window",
                                       command=self._request_focus_point_selection)
        pick_focus_button.pack(anchor="w", pady=(2, 2))
        self._camera_pick_focus_button = pick_focus_button
        focus_point_row = ttk.Frame(group)
        focus_point_row.pack(fill="x", pady=(0, 2))
        self._camera_focus_point_row = focus_point_row
        focus_point_label = ttk.Label(focus_point_row, textvariable=self.focus_point_readout_var)
        focus_point_label.pack(side="left", anchor="w")
        reset_focus_button = ttk.Button(
            focus_point_row, text="Reset point to center",
            command=lambda: self._reset_camera_setting("CAMERA_FOCUS_POINT"),
        )
        reset_focus_button.pack(side="right")
        self._bind_camera_double_click_reset(focus_point_label, "CAMERA_FOCUS_POINT")
        self._bind_camera_double_click_reset(reset_focus_button, "CAMERA_FOCUS_POINT")
        self._camera_focus_distance_readout = ttk.Label(group, textvariable=self.focus_distance_readout_var)
        self._camera_focus_distance_readout.pack(anchor="w", pady=(0, 4))
        self._make_camera_slider(group, "Focus distance (manual)", self.camera_focus_distance_var, 0.001, 12.0, "{:.2f}", "CAMERA_FOCUS_DISTANCE")
        self._make_camera_slider(group, "Camera zoom", self.camera_zoom_var, 0.125, 16.0, "{:.2f}×", "CAMERA_ZOOM")
        self._make_camera_slider(group, "Aperture radius", self.camera_aperture_radius_var, 0.0, 0.50, "{:.3f}", "CAMERA_APERTURE_RADIUS")
        sample_row = ttk.Frame(group); sample_row.pack(fill="x", pady=2)
        self._camera_sample_row = sample_row
        sample_label = ttk.Label(sample_row, text="Lens samples", width=25)
        sample_label.pack(side="left")
        sample_combo = ttk.Combobox(sample_row, textvariable=self.camera_dof_samples_var,
                                    values=("4", "6", "8"), state="readonly", width=8)
        sample_combo.pack(side="left", fill="x", expand=True)
        sample_combo.bind("<<ComboboxSelected>>", self._publish_camera_lens_settings)
        self._bind_camera_double_click_reset(sample_combo, "CAMERA_DOF_SAMPLES")
        self._bind_camera_double_click_reset(sample_label, "CAMERA_DOF_SAMPLES")
        self._make_camera_slider(group, "Lens distortion", self.camera_lens_distortion_var, -0.25, 0.25, "{:+.3f}", "CAMERA_LENS_DISTORTION")
        self._make_camera_slider(group, "Vignette", self.camera_vignette_var, 0.0, 1.0, "{:.2f}", "CAMERA_VIGNETTE")
        self._make_camera_slider(group, "Chromatic aberration", self.camera_chromatic_aberration_var, 0.0, 0.006, "{:.4f}", "CAMERA_CHROMATIC_ABERRATION")
        self._make_camera_slider(group, "Exposure (EV)", self.camera_exposure_var, -4.0, 4.0, "{:+.2f}", "CAMERA_EXPOSURE_EV")
        self._make_camera_slider(group, "Contrast", self.camera_contrast_var, 0.5, 1.8, "{:.2f}", "CAMERA_CONTRAST")
        self._make_camera_slider(group, "Saturation", self.camera_saturation_var, 0.0, 2.0, "{:.2f}", "CAMERA_SATURATION")
        tone_row = ttk.Frame(group); tone_row.pack(fill="x", pady=2)
        tone_label = ttk.Label(tone_row, text="Tone mapping", width=25)
        tone_label.pack(side="left")
        tone_combo = ttk.Combobox(tone_row, textvariable=self.camera_tone_mapping_var,
                                  values=CAMERA_TONE_MAPPING_MODES, state="readonly", width=18)
        tone_combo.pack(side="left", fill="x", expand=True)
        tone_combo.bind("<<ComboboxSelected>>", self._publish_camera_lens_settings)
        self._bind_camera_double_click_reset(tone_combo, "CAMERA_TONE_MAPPING")
        self._bind_camera_double_click_reset(tone_label, "CAMERA_TONE_MAPPING")
        self._update_camera_lens_labels()
        self._update_camera_lens_control_visibility()

    def _update_camera_lens_control_visibility(self):
        """Expose only the depth-of-field controls that currently affect the image."""
        if not hasattr(self, "_camera_dof_check"):
            return
        dof_enabled = bool(self.camera_dof_enabled_var.get())
        autofocus_enabled = dof_enabled and bool(self.camera_autofocus_var.get())
        aperture_enabled = dof_enabled and float(self.camera_aperture_radius_var.get()) > 1e-8

        def show(widget, visible, *, before=None, **pack_options):
            if visible:
                if widget.winfo_manager() != "pack":
                    if before is not None and before.winfo_manager() == "pack":
                        widget.pack(before=before, **pack_options)
                    else:
                        widget.pack(**pack_options)
            elif widget.winfo_manager():
                widget.pack_forget()

        focus_slider = self._camera_slider_rows["CAMERA_FOCUS_DISTANCE"]
        zoom_slider = self._camera_slider_rows["CAMERA_ZOOM"]
        aperture_slider = self._camera_slider_rows["CAMERA_APERTURE_RADIUS"]
        distortion_slider = self._camera_slider_rows["CAMERA_LENS_DISTORTION"]
        show(self._camera_autofocus_check, dof_enabled, before=zoom_slider, anchor="w", pady=2)
        show(self._camera_pick_focus_button, autofocus_enabled, before=zoom_slider, anchor="w", pady=(2, 2))
        show(self._camera_focus_point_row, autofocus_enabled, before=zoom_slider, fill="x", pady=(0, 2))
        show(self._camera_focus_distance_readout, autofocus_enabled, before=zoom_slider, anchor="w", pady=(0, 4))
        show(focus_slider, dof_enabled and not autofocus_enabled, before=zoom_slider, fill="x", pady=2)
        show(aperture_slider, dof_enabled, before=distortion_slider, fill="x", pady=2)
        show(self._camera_sample_row, aperture_enabled, before=distortion_slider, fill="x", pady=2)

    def _update_camera_lens_labels(self):
        for label, (widget, format_string, variable) in self._camera_slider_labels.items():
            try:
                widget.configure(text=format_string.format(float(variable.get())))
            except (tk.TclError, ValueError, TypeError):
                pass

    def _request_focus_point_selection(self):
        """Arm a one-click focus-point picker in the renderer viewport."""
        global CAMERA_FOCUS_SELECT_REQUESTED
        CAMERA_FOCUS_SELECT_REQUESTED = True
        self.status.set("Click a point in the render window to use it for autofocus.")

    def _publish_camera_lens_settings(self, _value=None):
        global CAMERA_DOF_ENABLED, CAMERA_AUTOFOCUS_ENABLED, CAMERA_ZOOM
        global CAMERA_ZOOM_MIN, CAMERA_ZOOM_MAX, CAMERA_FOCUS_DISTANCE_MIN, CAMERA_FOCUS_DISTANCE_MAX
        global CAMERA_APERTURE_RADIUS_MIN, CAMERA_APERTURE_RADIUS_MAX
        global CAMERA_FOCUS_DISTANCE, CAMERA_APERTURE_RADIUS, CAMERA_DOF_SAMPLES
        global CAMERA_LENS_DISTORTION, CAMERA_VIGNETTE, CAMERA_CHROMATIC_ABERRATION
        global CAMERA_EXPOSURE_EV, CAMERA_CONTRAST, CAMERA_SATURATION, CAMERA_TONE_MAPPING
        CAMERA_DOF_ENABLED = bool(self.camera_dof_enabled_var.get())
        CAMERA_AUTOFOCUS_ENABLED = bool(self.camera_autofocus_var.get())
        CAMERA_ZOOM = max(CAMERA_ZOOM_MIN, min(CAMERA_ZOOM_MAX, float(self.camera_zoom_var.get())))
        CAMERA_FOCUS_DISTANCE = max(CAMERA_FOCUS_DISTANCE_MIN, min(CAMERA_FOCUS_DISTANCE_MAX, float(self.camera_focus_distance_var.get())))
        CAMERA_APERTURE_RADIUS = max(CAMERA_APERTURE_RADIUS_MIN, min(CAMERA_APERTURE_RADIUS_MAX, float(self.camera_aperture_radius_var.get())))
        try:
            samples = int(self.camera_dof_samples_var.get())
        except (ValueError, TypeError):
            samples = 4
        CAMERA_DOF_SAMPLES = samples if samples in (4, 6, 8) else 4
        CAMERA_LENS_DISTORTION = max(-0.25, min(0.25, float(self.camera_lens_distortion_var.get())))
        CAMERA_VIGNETTE = max(0.0, min(1.0, float(self.camera_vignette_var.get())))
        CAMERA_CHROMATIC_ABERRATION = max(0.0, min(0.006, float(self.camera_chromatic_aberration_var.get())))
        CAMERA_EXPOSURE_EV = max(-4.0, min(4.0, float(self.camera_exposure_var.get())))
        CAMERA_CONTRAST = max(0.5, min(1.8, float(self.camera_contrast_var.get())))
        CAMERA_SATURATION = max(0.0, min(2.0, float(self.camera_saturation_var.get())))
        selected_tone = self.camera_tone_mapping_var.get()
        CAMERA_TONE_MAPPING = selected_tone if selected_tone in CAMERA_TONE_MAPPING_IDS else "Off"
        if not CAMERA_AUTOFOCUS_ENABLED:
            self.focus_distance_readout_var.set("Autofocus distance: disabled")
        self._update_camera_lens_labels()
        self._update_camera_lens_control_visibility()
        if hasattr(self, "_setting_rows"):
            self._filter_settings()
        FIXED_UNIFORMS.update(build_fixed_uniforms())
        self.settings_changed = True

    def _restore_camera_lens_settings(self, data):
        """Restore validated camera values from old/new profiles and bookmarks."""
        global CAMERA_DOF_ENABLED, CAMERA_AUTOFOCUS_ENABLED, CAMERA_ZOOM, CAMERA_FOCUS_POINT
        global CAMERA_ZOOM_MIN, CAMERA_ZOOM_MAX, CAMERA_FOCUS_DISTANCE_MIN, CAMERA_FOCUS_DISTANCE_MAX
        global CAMERA_APERTURE_RADIUS_MIN, CAMERA_APERTURE_RADIUS_MAX
        global CAMERA_FOCUS_DISTANCE, CAMERA_APERTURE_RADIUS, CAMERA_DOF_SAMPLES
        global CAMERA_LENS_DISTORTION, CAMERA_VIGNETTE, CAMERA_CHROMATIC_ABERRATION
        global CAMERA_EXPOSURE_EV, CAMERA_CONTRAST, CAMERA_SATURATION, CAMERA_TONE_MAPPING
        if not isinstance(data, dict):
            return
        CAMERA_DOF_ENABLED = bool(data.get("CAMERA_DOF_ENABLED", CAMERA_DOF_ENABLED))
        CAMERA_AUTOFOCUS_ENABLED = bool(data.get("CAMERA_AUTOFOCUS_ENABLED", CAMERA_AUTOFOCUS_ENABLED))
        CAMERA_ZOOM = max(CAMERA_ZOOM_MIN, min(CAMERA_ZOOM_MAX, float(data.get("CAMERA_ZOOM", CAMERA_ZOOM))))
        raw_focus_point = data.get("CAMERA_FOCUS_POINT", CAMERA_FOCUS_POINT)
        if isinstance(raw_focus_point, (list, tuple)) and len(raw_focus_point) == 2:
            try:
                CAMERA_FOCUS_POINT = tuple(max(0.0, min(1.0, float(v))) for v in raw_focus_point)
            except (TypeError, ValueError, OverflowError):
                pass
        CAMERA_FOCUS_DISTANCE = max(CAMERA_FOCUS_DISTANCE_MIN, min(CAMERA_FOCUS_DISTANCE_MAX, float(data.get("CAMERA_FOCUS_DISTANCE", CAMERA_FOCUS_DISTANCE))))
        CAMERA_APERTURE_RADIUS = max(CAMERA_APERTURE_RADIUS_MIN, min(CAMERA_APERTURE_RADIUS_MAX, float(data.get("CAMERA_APERTURE_RADIUS", CAMERA_APERTURE_RADIUS))))
        try:
            sample_count = int(data.get("CAMERA_DOF_SAMPLES", CAMERA_DOF_SAMPLES))
        except (ValueError, TypeError):
            sample_count = CAMERA_DOF_SAMPLES
        CAMERA_DOF_SAMPLES = sample_count if sample_count in (4, 6, 8) else 4
        CAMERA_LENS_DISTORTION = max(-0.25, min(0.25, float(data.get("CAMERA_LENS_DISTORTION", CAMERA_LENS_DISTORTION))))
        CAMERA_VIGNETTE = max(0.0, min(1.0, float(data.get("CAMERA_VIGNETTE", CAMERA_VIGNETTE))))
        CAMERA_CHROMATIC_ABERRATION = max(0.0, min(0.006, float(data.get("CAMERA_CHROMATIC_ABERRATION", CAMERA_CHROMATIC_ABERRATION))))
        CAMERA_EXPOSURE_EV = max(-4.0, min(4.0, float(data.get("CAMERA_EXPOSURE_EV", CAMERA_EXPOSURE_EV))))
        CAMERA_CONTRAST = max(0.5, min(1.8, float(data.get("CAMERA_CONTRAST", CAMERA_CONTRAST))))
        CAMERA_SATURATION = max(0.0, min(2.0, float(data.get("CAMERA_SATURATION", CAMERA_SATURATION))))
        tone = data.get("CAMERA_TONE_MAPPING", CAMERA_TONE_MAPPING)
        CAMERA_TONE_MAPPING = tone if tone in CAMERA_TONE_MAPPING_IDS else "Off"

    def _projection_morph_description(self, value):
        value = max(0.0, min(2.0, float(value)))
        if abs(value - 1.0) < 0.015:
            return f"{value:.2f} · Parallel projection"
        if value < 1.0:
            return f"{value:.2f} · Perspective → Parallel"
        return f"{value:.2f} · Parallel → Reverse perspective"

    def _update_projection_morph_controls(self):
        if not hasattr(self, "_projection_morph_frame"):
            return
        if self.projection_mode_var.get() == SMOOTH_PROJECTION_MODE:
            self._projection_morph_frame.pack(fill="x", pady=(5, 0))
        else:
            self._projection_morph_frame.pack_forget()

    def _publish_projection_morph(self, value, *, update_status=True):
        global PROJECTION_MORPH
        try:
            value = float(value)
        except (TypeError, ValueError):
            return
        if not math.isfinite(value):
            return
        value = max(0.0, min(2.0, value))
        PROJECTION_MORPH = value
        self.projection_morph_label_var.set(self._projection_morph_description(value))
        self.settings_changed = True
        if update_status:
            self.status.set(f"Projection morph: {self._projection_morph_description(value)}.")

    def _on_projection_morph_change(self, value=None):
        if self._projection_animation_active and not self._projection_animation_update:
            self._stop_projection_animation()
        if value is None:
            value = self.projection_morph_var.get()
        self._publish_projection_morph(value)

    def _stop_projection_animation(self):
        self._projection_animation_active = False
        if self._projection_animation_after_id is not None:
            try:
                self.window.after_cancel(self._projection_animation_after_id)
            except tk.TclError:
                pass
            self._projection_animation_after_id = None
        if hasattr(self, "_projection_animation_button"):
            self._projection_animation_button.configure(text="Play transition to reverse perspective")

    def _play_projection_morph(self):
        if self._projection_animation_active:
            self._stop_projection_animation()
            self.status.set("Projection transition stopped.")
            return
        if self.projection_mode_var.get() != SMOOTH_PROJECTION_MODE:
            self.projection_mode_var.set(SMOOTH_PROJECTION_MODE)
            self._on_projection_change()
        start_value = max(0.0, min(2.0, float(self.projection_morph_var.get())))
        if start_value >= 1.999:
            start_value = 0.0
            self.projection_morph_var.set(start_value)
            self._publish_projection_morph(start_value, update_status=False)
        self._projection_animation_start_value = start_value
        self._projection_animation_start_time = time.perf_counter()
        self._projection_animation_active = True
        self._projection_animation_button.configure(text="Stop transition")
        self.status.set("Animating perspective → parallel → reverse perspective.")
        self._tick_projection_morph_animation()

    def _tick_projection_morph_animation(self):
        if not self._projection_animation_active:
            return
        elapsed = max(0.0, time.perf_counter() - self._projection_animation_start_time)
        progress = min(1.0, elapsed / max(0.25, self._projection_animation_duration))
        # Smoothstep avoids abrupt velocity changes at either end of the animation.
        eased = progress * progress * (3.0 - 2.0 * progress)
        value = self._projection_animation_start_value + (2.0 - self._projection_animation_start_value) * eased
        self._projection_animation_update = True
        try:
            self.projection_morph_var.set(value)
            self._publish_projection_morph(value, update_status=False)
        finally:
            self._projection_animation_update = False
        if progress >= 1.0:
            self._projection_animation_active = False
            self._projection_animation_after_id = None
            self._projection_animation_button.configure(text="Play transition to reverse perspective")
            self.status.set("Projection transition complete at reverse perspective.")
        else:
            self._projection_animation_after_id = self.window.after(16, self._tick_projection_morph_animation)

    def _on_projection_change(self, _event=None):
        """Publish projection changes immediately to the live renderer."""
        global PROJECTION_MODE
        selected = self.projection_mode_var.get()
        if selected not in PROJECTION_MODE_IDS:
            selected = "Perspective projection"
            self.projection_mode_var.set(selected)
        PROJECTION_MODE = selected
        if selected != SMOOTH_PROJECTION_MODE and self._projection_animation_active:
            self._stop_projection_animation()
        self._update_projection_morph_controls()
        self.settings_changed = True
        self.status.set(f"Camera projection: {PROJECTION_MODE}.")

    def _build_geometry_controls(self, parent):
        """Choose a fast analytic/numerical test surface and tune its shell."""
        group = self._create_collapsible_section(parent, "Test geometry preview", expanded=False)
        ttk.Label(
            group,
            text=(
                "Geometry-specific controls appear here. Hollow primitive shells use boundary thickness; "
                "Menger uses subdivision depth; a multi-object scene has per-object transform and shape controls."
            ),
            wraplength=440,
        ).pack(anchor="w", pady=(0, 5))

        self.geometry_parameter_frame = ttk.Frame(group)
        self.geometry_parameter_frame.pack(fill="x", pady=(5, 0))
        self._geometry_parameter_rows = {}
        self._geometry_value_labels = {}
        self._make_geometry_slider(self.geometry_parameter_frame, "GEOMETRY_RADIUS", "Radius / half-width", self.geometry_radius_var, 0.15, 1.4)
        self._make_geometry_slider(self.geometry_parameter_frame, "GEOMETRY_RADIUS_2", "Clifford second radius", self.geometry_radius2_var, 0.15, 1.4)
        self._make_geometry_slider(self.geometry_parameter_frame, "GEOMETRY_THICKNESS", "Boundary thickness", self.geometry_thickness_var, 0.02, 0.50)
        menger_row = ttk.Frame(group)
        menger_row.pack(fill="x", pady=(4, 0))
        ttk.Label(menger_row, text="Menger depth (iterations)", width=22).pack(side="left")
        ttk.Scale(menger_row, from_=1, to=7, variable=self.menger_iterations_var,
                  command=self._on_live_geometry_change).pack(side="left", fill="x", expand=True, padx=(4, 7))
        self._menger_value_label = ttk.Label(menger_row, width=6, anchor="e")
        self._menger_value_label.pack(side="right")
        self._menger_controls_row = menger_row
        self._build_scene_object_editor(group)
        self._update_geometry_controls()

    def _build_scene_object_editor(self, parent):
        frame = ttk.LabelFrame(parent, text="Multi-object scene (up to 8 objects)", padding=6)
        self._scene_editor_frame = frame
        frame.pack(fill="x", pady=(6, 0))
        pick_row = ttk.Frame(frame); pick_row.pack(fill="x", pady=2)
        ttk.Label(pick_row, text="Selected object", width=17).pack(side="left")
        self.scene_object_combo = ttk.Combobox(pick_row, textvariable=self.scene_object_var, state="readonly", width=18)
        self.scene_object_combo.pack(side="left", fill="x", expand=True)
        self.scene_object_combo.bind("<<ComboboxSelected>>", self._on_scene_object_selection)
        type_row = ttk.Frame(frame); type_row.pack(fill="x", pady=2)
        ttk.Label(type_row, text="Name", width=17).pack(side="left")
        ttk.Entry(type_row, textvariable=self.scene_object_name_var, width=13).pack(side="left", fill="x", expand=True)
        ttk.Label(type_row, text="Type").pack(side="left", padx=(6, 2))
        type_combo = ttk.Combobox(type_row, textvariable=self.scene_object_type_var,
                                  values=tuple(SCENE_OBJECT_TYPE_IDS), state="readonly", width=15)
        type_combo.pack(side="left")
        type_combo.bind("<<ComboboxSelected>>", lambda _event: self._update_scene_slider_labels())
        pos_frame = ttk.Frame(frame); pos_frame.pack(fill="x", pady=2)
        for idx, axis in enumerate(("x", "y", "z", "w")):
            ttk.Label(pos_frame, text=axis.upper()).pack(side="left", padx=(2, 1))
            ttk.Spinbox(pos_frame, from_=-2.0, to=2.0, increment=0.05,
                        textvariable=self.scene_position_vars[idx], width=6).pack(side="left", padx=(0, 3))
        self._scene_radius_rows = {}
        self._scene_radius_rows["radius"] = self._make_scene_slider(frame, "Radius / half-width", self.scene_radius_var, 0.10, 0.90)
        self._scene_radius_rows["radius2"] = self._make_scene_slider(frame, "Torus second radius", self.scene_radius2_var, 0.10, 0.90)
        self._scene_radius_rows["thickness"] = self._make_scene_slider(frame, "Boundary thickness", self.scene_thickness_var, 0.02, 0.50)
        material_group = ttk.LabelFrame(frame, text="Selected object's material", padding=5)
        material_group.pack(fill="x", pady=(5, 0))
        material_row = ttk.Frame(material_group); material_row.pack(fill="x", pady=2)
        ttk.Label(material_row, text="Material", width=22).pack(side="left")
        self.scene_material_combo = ttk.Combobox(
            material_row, textvariable=self.scene_material_var,
            values=tuple(SCENE_MATERIAL_MODE_IDS), state="readonly", width=16,
        )
        self.scene_material_combo.pack(side="left", fill="x", expand=True)
        self.scene_material_combo.bind("<<ComboboxSelected>>", self._on_scene_material_change)
        color_row = ttk.Frame(material_group); color_row.pack(fill="x", pady=2)
        ttk.Label(color_row, text="Object color", width=22).pack(side="left")
        self._scene_color_swatch = tk.Label(color_row, text="", width=8, relief="groove")
        self._scene_color_swatch.pack(side="left", padx=(0, 6))
        ttk.Button(color_row, text="Choose color…", command=self._choose_scene_object_color).pack(side="left")
        self._scene_material_rows = {}
        self._scene_material_rows["roughness"] = self._make_scene_material_slider(material_group, "Roughness", self.scene_roughness_var, 0.0, 1.0)
        self._scene_material_rows["reflection_strength"] = self._make_scene_material_slider(material_group, "Reflection strength", self.scene_reflection_var, 0.0, 3.0)
        self._scene_material_rows["ior"] = self._make_scene_material_slider(material_group, "Index of refraction", self.scene_ior_var, 1.0, 2.6)
        self._scene_material_rows["transmission"] = self._make_scene_material_slider(material_group, "Transmission", self.scene_transmission_var, 0.0, 1.0)
        btns = ttk.Frame(frame); btns.pack(fill="x", pady=(4, 0))
        ttk.Button(btns, text="Apply move / shape", command=self._apply_scene_object_edit).pack(side="left", padx=(0, 4))
        ttk.Button(btns, text="Add object", command=self._add_scene_object).pack(side="left", padx=4)
        ttk.Button(btns, text="Delete selected", command=self._delete_scene_object).pack(side="left", padx=4)
        ttk.Label(frame, text="Positions are 4D world coordinates. Choose Global to inherit the main material, or assign a different material and color to each object.",
                  wraplength=440).pack(anchor="w", pady=(4, 0))
        self._refresh_scene_object_list()

    def _make_scene_material_slider(self, parent, label, variable, minimum, maximum):
        row = ttk.Frame(parent); row.pack(fill="x", pady=1)
        ttk.Label(row, text=label, width=22).pack(side="left")
        ttk.Scale(row, from_=minimum, to=maximum, variable=variable,
                  command=lambda _value: self._update_scene_material_labels()).pack(side="left", fill="x", expand=True, padx=(4, 7))
        value_label = ttk.Label(row, width=6, anchor="e"); value_label.pack(side="right")
        row.value_label = value_label
        return row

    def _update_scene_material_labels(self):
        values = (("roughness", self.scene_roughness_var), ("reflection_strength", self.scene_reflection_var),
                  ("ior", self.scene_ior_var), ("transmission", self.scene_transmission_var))
        for key, var in values:
            row = self._scene_material_rows.get(key)
            if row is not None:
                row.value_label.configure(text=f"{var.get():.2f}")
        mode = self.scene_material_var.get()
        if mode == "Global":
            visible = set()
        elif mode == "Standard":
            visible = set()
        elif mode == "Metallic":
            visible = {"roughness", "reflection_strength", "ior"}
        elif mode == "Dielectric":
            visible = {"roughness", "reflection_strength", "ior"}
        elif mode == "Glass":
            visible = {"roughness", "reflection_strength", "ior", "transmission"}
        else:  # Mirror
            visible = {"roughness", "reflection_strength"}
        for key, row in self._scene_material_rows.items():
            row.pack(fill="x", pady=1) if key in visible else row.pack_forget()
        if hasattr(self, "_scene_color_swatch"):
            self._scene_color_swatch.configure(bg=color_to_hex(self.scene_color))

    def _on_scene_material_change(self, _event=None):
        self._update_scene_material_labels()

    def _choose_scene_object_color(self):
        rgb, _hex = colorchooser.askcolor(color=color_to_hex(self.scene_color), parent=self.window, title="Choose object color")
        if rgb is not None:
            self.scene_color = tuple(float(channel) / 255.0 for channel in rgb)
            self._update_scene_material_labels()

    def _make_scene_slider(self, parent, label, variable, minimum, maximum):
        row = ttk.Frame(parent); row.pack(fill="x", pady=1)
        ttk.Label(row, text=label, width=22).pack(side="left")
        ttk.Scale(row, from_=minimum, to=maximum, variable=variable,
                  command=lambda _v: self._update_scene_slider_labels()).pack(side="left", fill="x", expand=True, padx=(4, 7))
        value_label = ttk.Label(row, width=6, anchor="e"); value_label.pack(side="right")
        row.value_label = value_label
        return row

    def _update_scene_slider_labels(self):
        for key, var in (("radius", self.scene_radius_var), ("radius2", self.scene_radius2_var), ("thickness", self.scene_thickness_var)):
            row = self._scene_radius_rows.get(key)
            if row is not None:
                row.value_label.configure(text=f"{var.get():.3f}")
        if self.scene_object_type_var.get() == "Clifford Torus":
            self._scene_radius_rows["radius2"].pack(fill="x", pady=1)
        else:
            self._scene_radius_rows["radius2"].pack_forget()

    def _refresh_scene_object_list(self, preferred_name=None):
        if not hasattr(self, "scene_object_combo"):
            return
        names = [obj["name"] for obj in SCENE_OBJECTS]
        self.scene_object_combo.configure(values=names)
        current = preferred_name or self.scene_object_var.get()
        if current not in names:
            current = names[0] if names else ""
        self.scene_object_var.set(current)
        self._load_selected_scene_object()

    def _load_selected_scene_object(self, *_args):
        name = self.scene_object_var.get()
        obj = next((item for item in SCENE_OBJECTS if item["name"] == name), None)
        if obj is None:
            self.scene_object_name_var.set("")
            return
        self.scene_object_name_var.set(obj["name"])
        self.scene_object_type_var.set(obj["type"])
        for variable, value in zip(self.scene_position_vars, obj["position"]):
            variable.set(float(value))
        self.scene_radius_var.set(float(obj["radius"]))
        self.scene_radius2_var.set(float(obj["radius2"]))
        self.scene_thickness_var.set(float(obj["thickness"]))
        self.scene_material_var.set(obj.get("material", "Global"))
        self.scene_color = tuple(obj.get("color", [0.95, 0.32, 0.18]))
        self.scene_roughness_var.set(float(obj.get("roughness", 0.18)))
        self.scene_reflection_var.set(float(obj.get("reflection_strength", 1.7)))
        self.scene_ior_var.set(float(obj.get("ior", 1.46)))
        self.scene_transmission_var.set(float(obj.get("transmission", 0.78)))
        self._update_scene_slider_labels()
        self._update_scene_material_labels()

    def _on_scene_object_selection(self, _event=None):
        self._load_selected_scene_object()

    def _publish_scene_objects(self, preferred_name=None):
        global SCENE_OBJECTS
        SCENE_OBJECTS = sanitize_scene_objects(SCENE_OBJECTS)
        FIXED_UNIFORMS.update(build_fixed_uniforms())
        self._refresh_scene_object_list(preferred_name)
        self._update_contextual_controls()
        self.settings_changed = True

    def _apply_scene_object_edit(self):
        global SCENE_OBJECTS
        selected = self.scene_object_var.get()
        index = next((i for i, obj in enumerate(SCENE_OBJECTS) if obj["name"] == selected), None)
        if index is None:
            self.status.set("Add an object before editing its position.")
            return
        obj_type = self.scene_object_type_var.get()
        if obj_type not in SCENE_OBJECT_TYPE_IDS:
            messagebox.showerror("Invalid object type", "Choose Sphere, Cube, or Clifford Torus.", parent=self.window)
            return
        try:
            position = [float(variable.get()) for variable in self.scene_position_vars]
            radius = float(self.scene_radius_var.get())
            radius2 = float(self.scene_radius2_var.get())
            thickness = float(self.scene_thickness_var.get())
            mat_rough = float(self.scene_roughness_var.get())
            mat_strength = float(self.scene_reflection_var.get())
            mat_ior = float(self.scene_ior_var.get())
            mat_transmission = float(self.scene_transmission_var.get())
            if not all(math.isfinite(v) for v in position + [radius, radius2, thickness, mat_rough, mat_strength, mat_ior, mat_transmission] + list(self.scene_color)):
                raise ValueError("All object values must be finite numbers.")
        except (ValueError, tk.TclError) as error:
            messagebox.showerror("Invalid object values", str(error), parent=self.window)
            return
        name = self.scene_object_name_var.get().strip()[:32] or f"{obj_type} {index + 1}"
        if any(i != index and obj["name"].casefold() == name.casefold() for i, obj in enumerate(SCENE_OBJECTS)):
            messagebox.showerror("Duplicate object name", "Each object needs a unique name.", parent=self.window)
            return
        SCENE_OBJECTS[index] = {
            "name": name, "type": obj_type,
            "position": [max(-2.0, min(2.0, v)) for v in position],
            "radius": max(0.10, min(0.90, radius)),
            "radius2": max(0.10, min(0.90, radius2)),
            "thickness": max(0.02, min(0.50, thickness)),
            "material": self.scene_material_var.get() if self.scene_material_var.get() in SCENE_MATERIAL_MODE_IDS else "Global",
            "color": [max(0.0, min(1.0, v)) for v in self.scene_color],
            "roughness": max(0.0, min(1.0, mat_rough)),
            "reflection_strength": max(0.0, min(3.0, mat_strength)),
            "ior": max(1.0, min(2.6, mat_ior)),
            "transmission": max(0.0, min(1.0, mat_transmission)),
        }
        self._publish_scene_objects(name)
        self.status.set(f'Updated scene object "{name}".')

    def _add_scene_object(self):
        global SCENE_OBJECTS
        if len(SCENE_OBJECTS) >= MAX_SCENE_OBJECTS:
            messagebox.showwarning("Scene is full", f"A scene supports at most {MAX_SCENE_OBJECTS} objects.", parent=self.window)
            return
        obj_type = self.scene_object_type_var.get()
        if obj_type not in SCENE_OBJECT_TYPE_IDS:
            obj_type = "Sphere"
        index = len(SCENE_OBJECTS) + 1
        name = f"{obj_type} {index}"
        suffix = index
        existing = {obj["name"].casefold() for obj in SCENE_OBJECTS}
        while name.casefold() in existing:
            suffix += 1; name = f"{obj_type} {suffix}"
        offsets = [(-0.65, -0.45, 0.1, 0.0), (0.0, 0.65, 0.1, 0.0), (0.65, -0.45, 0.1, 0.0), (0.0, 0.0, 0.65, 0.0), (0.0, 0.0, -0.65, 0.0)]
        pos = list(offsets[(len(SCENE_OBJECTS) - 1) % len(offsets)])
        color_seed = ((0.95, 0.32, 0.18), (0.18, 0.72, 1.0), (0.76, 0.35, 1.0), (0.35, 0.92, 0.48))
        SCENE_OBJECTS.append({"name": name, "type": obj_type, "position": pos,
                              "radius": 0.28, "radius2": 0.26, "thickness": 0.08,
                              "material": "Global", "color": list(color_seed[len(SCENE_OBJECTS) % len(color_seed)]),
                              "roughness": 0.18, "reflection_strength": 1.7, "ior": 1.46, "transmission": 0.78})
        self._publish_scene_objects(name)
        self.status.set(f'Added scene object "{name}". Use the position fields to move it in 4D.')

    def _delete_scene_object(self):
        global SCENE_OBJECTS
        selected = self.scene_object_var.get()
        if not any(obj["name"] == selected for obj in SCENE_OBJECTS):
            return
        SCENE_OBJECTS = [obj for obj in SCENE_OBJECTS if obj["name"] != selected]
        self._publish_scene_objects()
        self.status.set(f'Deleted scene object "{selected}".')

    def _make_geometry_slider(self, parent, key, label, variable, minimum, maximum):
        row = ttk.Frame(parent)
        row.pack(fill="x", pady=2)
        self._geometry_parameter_rows[key] = row
        ttk.Label(row, text=label, width=22).pack(side="left")
        ttk.Scale(
            row, from_=minimum, to=maximum, variable=variable,
            command=self._on_live_geometry_change,
        ).pack(side="left", fill="x", expand=True, padx=(4, 7))
        value_label = ttk.Label(row, width=6, anchor="e")
        value_label.pack(side="right")
        self._geometry_value_labels[key] = value_label

    def _update_geometry_controls(self):
        mode = self.object_mode_var.get()
        if mode in ("Fractal", "Multi-Object Scene"):
            self.geometry_parameter_frame.pack_forget()
        else:
            self.geometry_parameter_frame.pack(fill="x", pady=(5, 0))
        radius2_row = self._geometry_parameter_rows.get("GEOMETRY_RADIUS_2")
        thickness_row = self._geometry_parameter_rows.get("GEOMETRY_THICKNESS")
        if radius2_row is not None:
            if mode == "Clifford Torus": radius2_row.pack(fill="x", pady=2)
            else: radius2_row.pack_forget()
        radius_row = self._geometry_parameter_rows.get("GEOMETRY_RADIUS")
        if radius_row is not None:
            if mode == "Complex Function Graph": radius_row.pack_forget()
            elif mode not in ("Fractal", "Multi-Object Scene") and not radius_row.winfo_manager():
                radius_row.pack(fill="x", pady=2)
        if thickness_row is not None:
            if mode in ("Menger Sponge", "Fractal"): thickness_row.pack_forget()
            else: thickness_row.pack(fill="x", pady=2)
        if hasattr(self, "_menger_controls_row"):
            if mode == "Menger Sponge": self._menger_controls_row.pack(fill="x", pady=(4, 0))
            else: self._menger_controls_row.pack_forget()
            if hasattr(self, "_menger_value_label"):
                self._menger_value_label.configure(text=str(int(round(self.menger_iterations_var.get()))))
        if hasattr(self, "_scene_editor_frame"):
            if mode == "Multi-Object Scene": self._scene_editor_frame.pack(fill="x", pady=(6, 0))
            else: self._scene_editor_frame.pack_forget()
        for key, variable in (("GEOMETRY_RADIUS", self.geometry_radius_var),
                              ("GEOMETRY_RADIUS_2", self.geometry_radius2_var),
                              ("GEOMETRY_THICKNESS", self.geometry_thickness_var)):
            label = self._geometry_value_labels.get(key)
            if label is not None: label.configure(text=f"{variable.get():.3f}")

    def _on_object_mode_change(self, _event=None):
        global PALETTE_STYLE
        previous_mode = OBJECT_MODE
        self._publish_live_geometry()
        mode = self.object_mode_var.get()
        if mode == "Complex Function Graph" and previous_mode != mode:
            # Preserve the previous complex-function default behavior when
            # entering the graph scene from an ordinary fractal palette.
            if PALETTE_STYLE in FRACTAL_PALETTE_STYLES:
                PALETTE_STYLE = "Complex function"
                self.palette_style_var.set(PALETTE_STYLE)
        elif mode == "Fractal" and PALETTE_STYLE not in FRACTAL_PALETTE_STYLES:
            PALETTE_STYLE = "Classic"
            self.palette_style_var.set(PALETTE_STYLE)
        self._update_contextual_controls()
        self.status.set(f"Displaying {mode}; irrelevant settings are hidden.")

    def _on_live_geometry_change(self, _value=None):
        self._publish_live_geometry()
        self._update_geometry_controls()

    def _publish_live_geometry(self):
        global OBJECT_MODE, GEOMETRY_RADIUS, GEOMETRY_RADIUS_2, GEOMETRY_THICKNESS, MENGER_ITERATIONS
        mode = self.object_mode_var.get()
        OBJECT_MODE = mode if mode in OBJECT_MODE_IDS else "Fractal"
        GEOMETRY_RADIUS, GEOMETRY_RADIUS_2, GEOMETRY_THICKNESS = clamp_geometry_parameters(
            OBJECT_MODE, self.geometry_radius_var.get(), self.geometry_radius2_var.get(),
            self.geometry_thickness_var.get(),
        )
        MENGER_ITERATIONS = max(1, min(7, int(round(self.menger_iterations_var.get()))))
        self.menger_iterations_var.set(MENGER_ITERATIONS)
        self.geometry_radius_var.set(GEOMETRY_RADIUS)
        self.geometry_radius2_var.set(GEOMETRY_RADIUS_2)
        self.geometry_thickness_var.set(GEOMETRY_THICKNESS)
        FIXED_UNIFORMS.update(build_fixed_uniforms())
        self.settings_changed = True

    def _build_appearance_controls(self, parent):
        """Build a material UI whose controls appear only when applicable."""
        group = self._create_collapsible_section(parent, "Live material editor", expanded=False)
        self._material_core_frame = ttk.Frame(group)
        self._material_core_frame.pack(fill="x")
        core = self._material_core_frame
        palette_row = ttk.Frame(core); palette_row.pack(fill="x", pady=2)
        self._palette_style_row = palette_row
        ttk.Label(palette_row, text="Color palette", width=22).pack(side="left")
        palette_combo = ttk.Combobox(palette_row, textvariable=self.palette_style_var,
                                     values=FRACTAL_PALETTE_STYLES, state="readonly", width=18)
        self.palette_style_combo = palette_combo
        palette_combo.pack(side="right", fill="x", expand=True)
        palette_combo.bind("<<ComboboxSelected>>", self._on_live_material_change)
        glow_row = ttk.Frame(core); glow_row.pack(fill="x", pady=(3, 5))
        ttk.Label(glow_row, text="Unlit surface glow", width=22).pack(side="left")
        self.surface_glow_var = tk.DoubleVar(value=SURFACE_GLOW)
        self.surface_glow_scale = ttk.Scale(glow_row, from_=0.0, to=0.8, variable=self.surface_glow_var,
                                            command=self._on_surface_glow_change)
        self.surface_glow_scale.pack(side="left", fill="x", expand=True)

        mode_row = ttk.Frame(core); mode_row.pack(fill="x", pady=2)
        self._global_material_mode_row = mode_row
        ttk.Label(mode_row, text="Rendering material", width=22).pack(side="left")
        material_mode = ttk.Combobox(
            mode_row, textvariable=self.material_mode_var,
            values=("Standard", "Metallic", "Dielectric", "Glass", "Mirror"),
            state="readonly", width=18,
        )
        material_mode.pack(side="right", fill="x", expand=True)
        material_mode.bind("<<ComboboxSelected>>", self._on_live_material_change)

        style_row = ttk.Frame(core); style_row.pack(fill="x", pady=2)
        self._color_style_row = style_row
        ttk.Label(style_row, text="Color style", width=22).pack(side="left")
        style_combo = ttk.Combobox(style_row, textvariable=self.color_mode_var,
                                   values=("Palette", "Monochrome", "Ghost"), state="readonly", width=18)
        style_combo.pack(side="right", fill="x", expand=True)
        style_combo.bind("<<ComboboxSelected>>", self._on_live_material_change)
        self._color_mode_combo = style_combo
        self._ghost_help_label = ttk.Label(
            core,
            text="Ghost shows lower-iteration fractal regions as a faint, unlit tint along the primary ray. Ghost samples receive no lighting, shadows, reflections, refraction, or metallic effects.",
            wraplength=430,
        )
        self._ghost_help_label.pack(anchor="w", pady=(1, 2))

        preset_row = ttk.Frame(core); preset_row.pack(fill="x", pady=(5, 3))
        self._material_preset_row = preset_row
        ttk.Label(preset_row, text="Material preset", width=22).pack(side="left")
        preset = ttk.Combobox(preset_row, textvariable=self.material_preset_var,
                              values=("Custom", *MATERIAL_PRESETS.keys()), state="readonly", width=18)
        preset.pack(side="right", fill="x", expand=True)
        preset.bind("<<ComboboxSelected>>", self._apply_material_preset)

        self._anti_aliasing_check = ttk.Checkbutton(
            core, text="2×2 supersampling antialiasing (4 scene samples)",
            variable=self.anti_aliasing_var, command=self._on_live_material_change,
        )
        self._anti_aliasing_check.pack(anchor="w", pady=(5, 3))

        self._object_tint_frame = ttk.LabelFrame(core, text="Object tint", padding=5)
        self._object_tint_frame.pack(fill="x", pady=(4, 2))
        tint_frame = self._object_tint_frame
        ttk.Label(tint_frame, text="Shared tint for this material / scene", wraplength=440).pack(anchor="w", pady=(0, 2))
        self._wheel_canvas = tk.Canvas(tint_frame, width=self.wheel_size, height=self.wheel_size,
                                       highlightthickness=0, borderwidth=0)
        self._wheel_canvas.pack(anchor="center")
        self._wheel_canvas.create_image(0, 0, anchor="nw", image=self._wheel_photo)
        self._wheel_canvas.bind("<Button-1>", self._on_color_wheel_click)
        actions = ttk.Frame(tint_frame); actions.pack(fill="x", pady=(4, 0))
        self._color_swatch = tk.Label(actions, text="Selected tint", relief="groove", width=15, padx=6, pady=4)
        self._color_swatch.pack(side="left", padx=(0, 8))
        ttk.Button(actions, text="Choose exact color…", command=self._choose_exact_color).pack(side="left")
        for index, channel_name in enumerate(("Red", "Green", "Blue")):
            row = ttk.Frame(tint_frame); row.pack(fill="x", pady=1)
            ttk.Label(row, text=channel_name, width=22).pack(side="left")
            ttk.Scale(row, from_=0.0, to=1.0, variable=self.color_channel_vars[index],
                      command=lambda value, i=index: self._on_color_channel_change(i, value)).pack(
                          side="left", fill="x", expand=True, padx=(4, 7))

        # Standard-only legacy material controls.
        self._legacy_material_frame = ttk.LabelFrame(group, text="Standard / legacy highlight", padding=5)
        ttk.Checkbutton(self._legacy_material_frame, text="Legacy metallic highlight overlay",
                        variable=self.metallic_enabled_var,
                        command=self._on_live_material_change).pack(anchor="w", pady=2)
        gloss_row = ttk.Frame(self._legacy_material_frame); gloss_row.pack(fill="x", pady=2)
        ttk.Label(gloss_row, text="Glossiness", width=22).pack(side="left")
        ttk.Scale(gloss_row, from_=8.0, to=96.0, variable=self.metallic_glossiness_var,
                  command=self._on_live_material_change).pack(side="left", fill="x", expand=True, padx=(4, 7))
        self._metallic_glossiness_label = ttk.Label(gloss_row, width=6, anchor="e")
        self._metallic_glossiness_label.pack(side="right")

        # Reflective material controls.
        self._reflection_material_frame = ttk.LabelFrame(group, text="Reflection", padding=5)
        strength_row = ttk.Frame(self._reflection_material_frame); strength_row.pack(fill="x", pady=2)
        ttk.Label(strength_row, text="Reflection strength", width=22).pack(side="left")
        ttk.Scale(strength_row, from_=0.0, to=3.0, variable=self.metallic_reflection_var,
                  command=self._on_live_material_change).pack(side="left", fill="x", expand=True, padx=(4, 7))
        self._metallic_strength_label = ttk.Label(strength_row, width=6, anchor="e")
        self._metallic_strength_label.pack(side="right")
        rough_row = ttk.Frame(self._reflection_material_frame); rough_row.pack(fill="x", pady=2)
        self._material_roughness_row = rough_row
        ttk.Label(rough_row, text="Roughness (sharp → soft)", width=22).pack(side="left")
        ttk.Scale(rough_row, from_=0.0, to=1.0, variable=self.material_roughness_var,
                  command=self._on_live_material_change).pack(side="left", fill="x", expand=True, padx=(4, 7))
        self._roughness_label = ttk.Label(rough_row, width=6, anchor="e")
        self._roughness_label.pack(side="right")

        self._ior_material_frame = ttk.LabelFrame(group, text="IOR / Fresnel reflectance", padding=5)
        ior_row = ttk.Frame(self._ior_material_frame); ior_row.pack(fill="x", pady=2)
        ttk.Label(ior_row, text="Index of refraction (IOR)", width=22).pack(side="left")
        ttk.Scale(ior_row, from_=1.0, to=2.6, variable=self.material_ior_var,
                  command=self._on_live_material_change).pack(side="left", fill="x", expand=True, padx=(4, 7))
        self._ior_label = ttk.Label(ior_row, width=6, anchor="e")
        self._ior_label.pack(side="right")

        self._glass_material_frame = ttk.LabelFrame(group, text="Glass transmission", padding=5)
        ttk.Label(self._glass_material_frame, text="Transmission / absorption").pack(anchor="w")
        ttk.Scale(self._glass_material_frame, from_=0.0, to=1.0, variable=self.material_transmission_var,
                  command=self._on_live_material_change).pack(fill="x", padx=4, pady=2)
        self._glass_steps_frame = ttk.Frame(self._glass_material_frame); self._glass_steps_frame.pack(fill="x", pady=(4, 0))
        ttk.Label(self._glass_steps_frame, text="Glass path steps", width=22).pack(side="left")
        ttk.Scale(self._glass_steps_frame, from_=12, to=192, variable=self.glass_path_steps_var,
                  command=self._on_live_material_change).pack(side="left", fill="x", expand=True, padx=(4, 7))
        self._glass_steps_label = ttk.Label(self._glass_steps_frame, width=6, anchor="e")
        self._glass_steps_label.pack(side="right")
        self._glass_cap_frame = ttk.Frame(self._glass_material_frame); self._glass_cap_frame.pack(fill="x", pady=(4, 0))
        ttk.Label(self._glass_cap_frame, text="Fractal escape-test cap", width=22).pack(side="left")
        ttk.Scale(self._glass_cap_frame, from_=16, to=256, variable=self.glass_iteration_cap_var,
                  command=self._on_live_material_change).pack(side="left", fill="x", expand=True, padx=(4, 7))
        self._glass_cap_label = ttk.Label(self._glass_cap_frame, width=6, anchor="e")
        self._glass_cap_label.pack(side="right")
        ttk.Label(self._glass_material_frame,
                  text="The escape-test cap applies only to the fractal. Geometry scenes use distance fields / box traversal.",
                  wraplength=430).pack(anchor="w", pady=(4, 0))

        self._fractal_material_frame = ttk.LabelFrame(group, text="Fractal-specific settings", padding=5)
        self._build_quaternion_fractal_controls(self._fractal_material_frame)
        self._fractal_settings_separator = ttk.Separator(self._fractal_material_frame, orient="horizontal")
        self._fractal_settings_separator.pack(fill="x", pady=(5, 3))
        ttk.Label(self._fractal_material_frame, text="Coloring and orbit options", font=("TkDefaultFont", 9, "bold")).pack(anchor="w", pady=(1, 2))
        threshold_row = ttk.Frame(self._fractal_material_frame); threshold_row.pack(fill="x", pady=2)
        ttk.Label(threshold_row, text="Escape threshold", width=22).pack(side="left")
        threshold_combo = ttk.Combobox(
            threshold_row, textvariable=self.escape_threshold_var,
            values=ESCAPE_THRESHOLD_MODES, state="readonly", width=28,
        )
        threshold_combo.pack(side="right", fill="x", expand=True)
        threshold_combo.bind("<<ComboboxSelected>>", self._on_live_material_change)
        ttk.Label(self._fractal_material_frame, text="Distance palettes use the 4D anchor coordinates in Fractal mathematics and coloring.").pack(anchor="w", pady=(1, 2))
        ghost_palette_row = ttk.Frame(self._fractal_material_frame); ghost_palette_row.pack(fill="x", pady=2)
        self._ghost_palette_style_row = ghost_palette_row
        ttk.Label(ghost_palette_row, text="Ghost palette", width=22).pack(side="left")
        ghost_palette_combo = ttk.Combobox(
            ghost_palette_row, textvariable=self.ghost_palette_style_var,
            values=GHOST_PALETTE_STYLES, state="readonly", width=18,
        )
        ghost_palette_combo.pack(side="right", fill="x", expand=True)
        ghost_palette_combo.bind("<<ComboboxSelected>>", self._on_live_material_change)
        self._smooth_escape_check = ttk.Checkbutton(
            self._fractal_material_frame, text="Smooth orbit / escape coloring",
            variable=self.smooth_escape_var, command=self._on_live_material_change,
        )
        self._smooth_escape_check.pack(anchor="w", pady=2)
        self._distance_estimation_check = ttk.Checkbutton(
            self._fractal_material_frame,
            text="Adaptive orbit distance estimation (legacy + quaternion fractals)",
            variable=self.distance_estimation_var, command=self._on_live_material_change,
        )
        self._distance_estimation_check.pack(anchor="w", pady=2)
        de_hit_row = ttk.Frame(self._fractal_material_frame); de_hit_row.pack(fill="x", pady=2)
        self._de_hit_threshold_row = de_hit_row
        ttk.Label(de_hit_row, text="DE surface hit threshold", width=22).pack(side="left")
        ttk.Scale(de_hit_row, from_=0.0, to=0.05, variable=self.distance_estimation_hit_threshold_var,
                  command=self._on_live_material_change).pack(side="left", fill="x", expand=True, padx=(4, 7))
        self._de_hit_threshold_label = ttk.Label(
            de_hit_row, width=8, anchor="e", text=f"{DISTANCE_ESTIMATION_HIT_THRESHOLD:.4f}"
        )
        self._de_hit_threshold_label.pack(side="right")
        self._de_help_label = ttk.Label(
            self._fractal_material_frame,
            text="Distance estimates adapt ray steps for Complex 4D, Quaternion Mandelbrot and Quaternion Julia. Primitive shells use analytic signed distances; Menger uses hierarchical cell traversal.",
            wraplength=430,
        )
        self._de_help_label.pack(anchor="w", pady=(0, 3))
        smooth_row = ttk.Frame(self._fractal_material_frame); smooth_row.pack(fill="x", pady=2)
        self._smooth_scale_row = smooth_row
        ttk.Label(smooth_row, text="Smooth color scale", width=22).pack(side="left")
        ttk.Scale(smooth_row, from_=0.05, to=20.0, variable=self.smooth_color_scale_var,
                  command=self._on_live_material_change).pack(side="left", fill="x", expand=True, padx=(4, 7))
        self._smooth_scale_label = ttk.Label(smooth_row, width=6, anchor="e")
        self._smooth_scale_label.pack(side="right")
        detail_row = ttk.Frame(self._fractal_material_frame); detail_row.pack(fill="x", pady=2)
        self._detail_scale_row = detail_row
        ttk.Label(detail_row, text="Detail scale", width=22).pack(side="left")
        ttk.Scale(detail_row, from_=0.0, to=100.0, variable=self.detail_scale_var,
                  command=self._on_live_material_change).pack(side="left", fill="x", expand=True, padx=(4, 7))
        self._detail_scale_label = ttk.Label(detail_row, width=6, anchor="e")
        self._detail_scale_label.pack(side="right")

        self._multi_bounce_frame = ttk.LabelFrame(group, text="Multi-bounce optical paths", padding=5)
        ttk.Checkbutton(self._multi_bounce_frame, text="Continue rays through multiple reflections / refractions",
                        variable=self.multi_bounce_var, command=self._on_live_material_change).pack(anchor="w", pady=2)
        bounce_row = ttk.Frame(self._multi_bounce_frame); bounce_row.pack(fill="x", pady=2)
        self._max_bounces_row = bounce_row
        ttk.Label(bounce_row, text="Maximum interface bounces", width=22).pack(side="left")
        ttk.Scale(bounce_row, from_=1, to=16, variable=self.max_optical_bounces_var,
                  command=self._on_live_material_change).pack(side="left", fill="x", expand=True, padx=(4, 7))
        self._max_bounces_label = ttk.Label(bounce_row, width=6, anchor="e")
        self._max_bounces_label.pack(side="right")
        ttk.Label(self._multi_bounce_frame,
                  text="Experimental deterministic paths for Multi-Object Scene and Menger Sponge. Glass traces successive interfaces; reflective modes trace repeated hits. The cap is 16, but high limits can be very expensive, especially at deep Menger subdivision.",
                  wraplength=430).pack(anchor="w", pady=(3, 0))

        self._refresh_color_preview()
        self._update_metallic_controls()
        self._update_contextual_controls()

    def _build_quaternion_fractal_controls(self, parent):
        """Build fractal-family selection and fixed quaternion background sliders."""
        equation_row = ttk.Frame(parent)
        equation_row.pack(fill="x", pady=2)
        ttk.Label(equation_row, text="Fractal equation", width=22).pack(side="left")
        combo = ttk.Combobox(
            equation_row, textvariable=self.fractal_type_var,
            values=FRACTAL_TYPES, state="readonly", width=30,
        )
        combo.pack(side="left", fill="x", expand=True)
        combo.bind("<<ComboboxSelected>>", self._on_fractal_type_change)
        ttk.Label(
            parent,
            text=("Legacy mode varies the complex start z₀ and parameter c across 4D. "
                  "Quaternion modes iterate qₙ₊₁ = qₙ² + c with q = (x, y, z, w), "
                  "where w is the scalar part."),
            wraplength=440,
        ).pack(anchor="w", pady=(1, 4))

        self._quaternion_z0_frame = ttk.LabelFrame(parent, text="Quaternion Mandelbrot · fixed initial z₀", padding=4)
        self._build_quaternion_vector_sliders(self._quaternion_z0_frame, "QUATERNION_Z0", self.quaternion_z0_vars)
        ttk.Label(
            self._quaternion_z0_frame,
            text="The point in 4D space supplies c; this vector is the fixed starting quaternion.",
            wraplength=420,
        ).pack(anchor="w", pady=(2, 0))

        self._quaternion_c_frame = ttk.LabelFrame(parent, text="Quaternion Julia · fixed parameter c", padding=4)
        self._build_quaternion_vector_sliders(self._quaternion_c_frame, "QUATERNION_C", self.quaternion_c_vars)
        ttk.Label(
            self._quaternion_c_frame,
            text="The point in 4D space supplies q₀; this vector is the fixed quaternion parameter c.",
            wraplength=420,
        ).pack(anchor="w", pady=(2, 0))
        self._update_quaternion_fractal_control_visibility()

    def _build_quaternion_vector_sliders(self, parent, key, variables):
        for i, axis in enumerate(("X", "Y", "Z", "W")):
            row = ttk.Frame(parent)
            row.pack(fill="x", pady=1)
            ttk.Label(row, text=axis, width=5).pack(side="left")
            ttk.Scale(
                row, from_=-2.0, to=2.0, variable=variables[i],
                command=lambda value, k=key, index=i: self._on_quaternion_parameter_change(k, index, value),
            ).pack(side="left", fill="x", expand=True, padx=(4, 7))
            value_label = ttk.Label(row, width=7, anchor="e")
            value_label.pack(side="right")
            self._quaternion_value_labels[key].append(value_label)
            value_label.configure(text=f"{variables[i].get():+.2f}")

    def _on_fractal_type_change(self, _event=None):
        selected = self.fractal_type_var.get()
        if selected not in FRACTAL_TYPE_IDS:
            selected = FRACTAL_TYPES[0]
            self.fractal_type_var.set(selected)
        globals()["FRACTAL_TYPE"] = selected
        self._update_quaternion_fractal_control_visibility()
        if hasattr(self, "_setting_rows"):
            self._filter_settings()
        self.settings_changed = True
        self.status.set(f"Fractal equation: {selected}.")

    def _on_quaternion_parameter_change(self, key, index, value):
        try:
            parsed = max(-2.0, min(2.0, float(value)))
        except (TypeError, ValueError):
            return
        if key == "QUATERNION_Z0":
            values = [float(v.get()) for v in self.quaternion_z0_vars]
            values[index] = parsed
            globals()[key] = tuple(values)
            variables = self.quaternion_z0_vars
        else:
            values = [float(v.get()) for v in self.quaternion_c_vars]
            values[index] = parsed
            globals()["QUATERNION_C"] = tuple(values)
            variables = self.quaternion_c_vars
        self._quaternion_value_labels[key][index].configure(text=f"{parsed:+.2f}")
        self.settings_changed = True

    def _update_quaternion_fractal_control_visibility(self):
        """Show only the fixed quaternion vector that applies to the chosen equation."""
        if not hasattr(self, "_quaternion_z0_frame"):
            return
        if OBJECT_MODE != "Fractal":
            self._quaternion_z0_frame.pack_forget()
            self._quaternion_c_frame.pack_forget()
            # This nested frame lives inside fractal material controls; its outer
            # frame is hidden for geometry scenes by _update_contextual_controls.
            return
        family = self.fractal_type_var.get()
        separator = getattr(self, "_fractal_settings_separator", None)
        pack_options = {"fill": "x", "pady": (2, 2)}
        if separator is not None and separator.winfo_manager() == "pack":
            pack_options["before"] = separator
        if family == "Quaternion Mandelbrot":
            self._quaternion_z0_frame.pack(**pack_options)
            self._quaternion_c_frame.pack_forget()
        elif family == "Quaternion Julia":
            self._quaternion_z0_frame.pack_forget()
            self._quaternion_c_frame.pack(**pack_options)
        else:
            self._quaternion_z0_frame.pack_forget()
            self._quaternion_c_frame.pack_forget()

    def _pack_context_frame(self, frame, visible):
        """Show a material frame in a stable order even after mode switches."""
        if not visible:
            frame.pack_forget()
            return
        if frame.winfo_manager():
            return
        order = [
            getattr(self, "_material_core_frame", None),
            getattr(self, "_legacy_material_frame", None),
            getattr(self, "_reflection_material_frame", None),
            getattr(self, "_ior_material_frame", None),
            getattr(self, "_glass_material_frame", None),
            getattr(self, "_fractal_material_frame", None),
            getattr(self, "_multi_bounce_frame", None),
        ]
        try:
            index = order.index(frame)
        except ValueError:
            index = -1
        following = next((candidate for candidate in order[index + 1:]
                          if candidate is not None and candidate.winfo_manager()), None)
        if following is None:
            frame.pack(fill="x", pady=(4, 0))
        else:
            frame.pack(before=following, fill="x", pady=(4, 0))

    def _settings_context_allows(self, name):
        """Hide irrelevant controls based on the active render target."""
        mode = OBJECT_MODE
        fractal_only = {
            "ESCAPE_RADIUS_SQUARED", "PARAMETER_OFFSET_X", "PARAMETER_OFFSET_Y",
            "MAX_ITERATION", "MAX_STEPS", "STEP_SIZE", "SHADING_ITERATION_LIMIT", "NORMAL_EPSILON",
            "SCREENSHOT_ITERATIONS", "SCREENSHOT_MAX_STEPS", "SCREENSHOT_STEP_SIZE",
        }
        if name in fractal_only and mode != "Fractal":
            return False
        if name in ("SCREENSHOT_WIDTH", "SCREENSHOT_HEIGHT") and self.screenshot_relative_resolution_var.get():
            return False
        if name == "SCREENSHOT_RELATIVE_SCALE" and not self.screenshot_relative_resolution_var.get():
            return False
        if name == "ESCAPE_RADIUS_SQUARED" and self.escape_threshold_var.get() != "Fixed origin radius":
            return False
        if name in ("PARAMETER_OFFSET_X", "PARAMETER_OFFSET_Y") and self.fractal_type_var.get() != FRACTAL_TYPES[0]:
            return False
        # A Menger sponge uses depth-driven DDA traversal and exact cell-face
        # shadows; ordinary fractal shadow sample counts don't apply.
        if name in ("SHADOW_STEPS", "SCREENSHOT_SHADOW_STEPS") and mode == "Menger Sponge":
            return False
        if name in ("SMOOTH_COLOR_SCALE", "DETAIL_SCALE"):
            return False  # exposed as live sliders in the material editor
        return True

    def _on_screenshot_resolution_mode_change(self):
        global SCREENSHOT_RELATIVE_RESOLUTION_ENABLED
        SCREENSHOT_RELATIVE_RESOLUTION_ENABLED = bool(self.screenshot_relative_resolution_var.get())
        self._filter_settings()
        self.settings_changed = True

    def sync_window_dimensions(self, width, height):
        """Keep editable Window dimensions synchronized with the actual SDL window."""
        global WIDTH, HEIGHT
        width, height = max(320, int(width)), max(240, int(height))
        WIDTH, HEIGHT = width, height
        for name, value in (("WIDTH", width), ("HEIGHT", height)):
            entry = self.entries.get(name)
            if entry is not None:
                try:
                    if entry.get().strip() != str(value):
                        entry.delete(0, tk.END)
                        entry.insert(0, str(value))
                except tk.TclError:
                    pass

    def _update_contextual_controls(self):
        """Refresh mode-dependent geometry/material controls and searchable rows."""
        if not hasattr(self, "_reflection_material_frame"):
            return
        mode = OBJECT_MODE
        material = MATERIAL_MODE
        is_fractal = mode == "Fractal"
        is_complex_graph = mode == "Complex Function Graph"
        if "BOUND_RADIUS" in self._setting_rows:
            bound_row = self._setting_rows["BOUND_RADIUS"]
            if is_complex_graph:
                bound_row.pack_forget()
                section_info = self._collapsible_sections.get("Scene bounds")
                if section_info:
                    section_info["container"].pack_forget()
            else:
                section_info = self._collapsible_sections.get("Scene bounds")
                if section_info and not section_info["container"].winfo_manager():
                    section_info["container"].pack(fill="x", expand=True, pady=4)
                if not bound_row.winfo_manager():
                    bound_row.pack(fill="x", pady=3)
        if hasattr(self, "_complex_graph_controls"):
            if is_complex_graph:
                if not self._complex_graph_controls.winfo_manager():
                    self._complex_graph_controls.pack(fill="x", pady=(5, 0))
            elif self._complex_graph_controls.winfo_manager():
                self._complex_graph_controls.pack_forget()
        if hasattr(self, "complex_graph_line_detail_row"):
            if is_complex_graph and bool(self.complex_graph_input_lines_var.get()):
                self.complex_graph_line_detail_row.pack(fill="x", pady=1)
            else:
                self.complex_graph_line_detail_row.pack_forget()
        if hasattr(self, "ghost_overlay_strength_scale"):
            if GHOST_OVERLAY_ENABLED:
                if not self.ghost_overlay_strength_scale.winfo_manager():
                    self.ghost_overlay_strength_scale.pack(fill="x")
            else:
                self.ghost_overlay_strength_scale.pack_forget()
        is_menger = mode == "Menger Sponge"
        is_multi = mode == "Multi-Object Scene"
        reflective = material in ("Metallic", "Dielectric", "Glass", "Mirror")
        if hasattr(self, "_color_mode_combo"):
            if not is_fractal and self.color_mode_var.get() == "Ghost":
                self.color_mode_var.set("Palette")
                self._publish_live_material()
            ghost_mode = is_fractal and self.color_mode_var.get() == "Ghost"
            self._color_mode_combo.configure(values=("Palette", "Monochrome", "Ghost") if is_fractal
                                             else ("Palette", "Monochrome"))
            if hasattr(self, "_ghost_help_label"):
                if ghost_mode:
                    if not self._ghost_help_label.winfo_manager():
                        if self._material_preset_row.winfo_manager():
                            self._ghost_help_label.pack(before=self._material_preset_row, anchor="w", pady=(1, 2))
                        else:
                            self._ghost_help_label.pack(anchor="w", pady=(1, 2))
                elif self._ghost_help_label.winfo_manager():
                    self._ghost_help_label.pack_forget()
            # Ghost's escape palette replaces ordinary smooth orbit coloring,
            # so do not show controls that have no effect in that mode.
            if hasattr(self, "_smooth_escape_check"):
                smooth_enabled = bool(self.smooth_escape_var.get())
                if ghost_mode:
                    self._smooth_escape_check.pack_forget()
                    self._smooth_scale_row.pack_forget()
                else:
                    if not self._smooth_escape_check.winfo_manager():
                        self._smooth_escape_check.pack(before=self._distance_estimation_check, anchor="w", pady=2)
                    if smooth_enabled:
                        if not self._smooth_scale_row.winfo_manager():
                            self._smooth_scale_row.pack(before=self._detail_scale_row, fill="x", pady=2)
                    else:
                        self._smooth_scale_row.pack_forget()
            if hasattr(self, "_palette_style_row"):
                palette_mode = ((self.color_mode_var.get() == "Palette") and (is_fractal or is_complex_graph))
                ghost_palette_mode = ghost_mode
                if palette_mode:
                    if not self._palette_style_row.winfo_manager():
                        self._palette_style_row.pack(fill="x", pady=2)
                    if is_complex_graph:
                        graph_palettes = ("Classic", "Electric", "Fire", "Ocean", "Prismatic", "Ice", "Icebox Crystal", "Complex function", "Absolute value")
                        self.palette_style_combo.configure(values=graph_palettes)
                        if self.palette_style_var.get() not in graph_palettes:
                            self.palette_style_var.set("Complex function")
                            globals()["PALETTE_STYLE"] = "Complex function"
                    else:
                        self.palette_style_combo.configure(values=FRACTAL_PALETTE_STYLES)
                else:
                    self._palette_style_row.pack_forget()
                if ghost_palette_mode:
                    if not self._ghost_palette_style_row.winfo_manager():
                        self._ghost_palette_style_row.pack(before=self._distance_estimation_check, fill="x", pady=2)
                else:
                    self._ghost_palette_style_row.pack_forget()
            if hasattr(self, "_de_hit_threshold_row"):
                if is_fractal and self.distance_estimation_var.get():
                    if not self._de_hit_threshold_row.winfo_manager():
                        self._de_hit_threshold_row.pack(before=self._de_help_label, fill="x", pady=2)
                else:
                    self._de_hit_threshold_row.pack_forget()
        has_global_material_users = (not is_multi) or any(
            obj.get("material", "Global") == "Global" for obj in SCENE_OBJECTS
        )
        if hasattr(self, "_global_material_mode_row"):
            def set_row_visible(row, visible, before):
                if visible:
                    if not row.winfo_manager():
                        if before.winfo_manager():
                            row.pack(before=before, fill="x", pady=2)
                        else:
                            row.pack(fill="x", pady=2)
                elif row.winfo_manager():
                    row.pack_forget()
            set_row_visible(self._material_preset_row, has_global_material_users, self._anti_aliasing_check)
            set_row_visible(self._color_style_row, not is_multi,
                            self._material_preset_row if has_global_material_users else self._anti_aliasing_check)
            set_row_visible(self._global_material_mode_row, has_global_material_users,
                            self._color_style_row if not is_multi else self._material_preset_row)
            tint_is_used = (
                not is_multi
                and (
                    not is_fractal
                    or self.color_mode_var.get() == "Monochrome"
                    or material in ("Metallic", "Glass", "Mirror")
                    or (material == "Standard" and self.metallic_enabled_var.get())
                )
            )
            if tint_is_used:
                if not self._object_tint_frame.winfo_manager():
                    self._object_tint_frame.pack(fill="x", pady=(4, 2))
            elif self._object_tint_frame.winfo_manager():
                self._object_tint_frame.pack_forget()
        self._pack_context_frame(self._legacy_material_frame, has_global_material_users and material == "Standard")
        self._pack_context_frame(self._reflection_material_frame, has_global_material_users and (reflective or (material == "Standard" and self.metallic_enabled_var.get())))
        # In Standard mode only show reflection-strength subcontrols when legacy overlay is on.
        for child in self._legacy_material_frame.winfo_children():
            if isinstance(child, ttk.Frame) and child.winfo_children():
                lbl = child.winfo_children()[0]
                if isinstance(lbl, ttk.Label) and lbl.cget("text") == "Glossiness":
                    child.pack(fill="x", pady=2) if self.metallic_enabled_var.get() else child.pack_forget()
        self._pack_context_frame(self._ior_material_frame, has_global_material_users and material in ("Metallic", "Dielectric", "Glass"))
        if hasattr(self, "_material_roughness_row"):
            self._material_roughness_row.pack(fill="x", pady=2) if reflective else self._material_roughness_row.pack_forget()
        self._pack_context_frame(self._glass_material_frame, has_global_material_users and material == "Glass")
        if has_global_material_users and material == "Glass":
            single_path_targets = ("Fractal", "4D Sphere", "4D Cube", "Clifford Torus")
            show_glass_steps = mode in single_path_targets or (is_multi and not MULTI_BOUNCE_ENABLED)
            self._glass_steps_frame.pack(fill="x", pady=(4, 0)) if show_glass_steps else self._glass_steps_frame.pack_forget()
            self._glass_cap_frame.pack(fill="x", pady=(4, 0)) if is_fractal else self._glass_cap_frame.pack_forget()
        self._pack_context_frame(self._fractal_material_frame, is_fractal)
        has_object_optics = is_multi and any(
            obj.get("material", "Global") in ("Metallic", "Dielectric", "Glass", "Mirror")
            for obj in SCENE_OBJECTS
        )
        global_material_optics = has_global_material_users and material != "Standard"
        show_multi_bounce = (is_menger and material != "Standard") or (
            is_multi and (global_material_optics or has_object_optics)
        )
        self._pack_context_frame(self._multi_bounce_frame, show_multi_bounce)
        if hasattr(self, "_max_bounces_row"):
            self._max_bounces_row.pack(fill="x", pady=2) if MULTI_BOUNCE_ENABLED else self._max_bounces_row.pack_forget()
        self._update_geometry_controls()
        self._update_quaternion_fractal_control_visibility()
        self._refresh_world_interaction_controls()
        if hasattr(self, "_floor_height_label"):
            self._update_floor_controls()
        if hasattr(self, "_setting_rows"):
            self._filter_settings()
        if hasattr(self, "_max_bounces_label"):
            self._max_bounces_label.configure(text=str(max(1, min(16, int(round(self.max_optical_bounces_var.get()))))))

    def _teleport_to_axis_point(self, point):
        """Teleport to a positive 4D unit-axis point and face the origin."""
        if OBJECT_MODE != "Fractal":
            self.status.set("Axis viewpoints are intended for Fractal object mode.")
            return
        if self.on_teleport is None:
            self.status.set("Camera teleport is unavailable.")
            return
        position = np.asarray(point, dtype=np.float32)
        rotation = rotation_looking_toward(-position)
        state = self.get_current_state() if self.get_current_state is not None else {}
        state = dict(state)
        state["camera_position"] = position.astype(float).tolist()
        state["camera_rotation"] = rotation.astype(float).tolist()
        state.setdefault("light_position", list(create_light_position()))
        state.setdefault("move_speed", MOVE_SPEED)
        try:
            self.on_teleport(state)
        except (ValueError, TypeError, KeyError) as error:
            self.status.set(f"Could not teleport to axis point: {error}")
            return
        self.status.set("Teleported to 4D axis point and aimed at the origin.")

    def _build_world_interaction_controls(self, parent):
        """Build navigation, observer marker, and half-space clipping controls."""
        navigation = self._create_collapsible_section(parent, "Navigation constraints", expanded=False)
        ttk.Checkbutton(
            navigation,
            text="Keep camera upright (lock world-up Y)",
            variable=self.world_up_lock_var,
            command=self._publish_world_interaction_settings,
        ).pack(anchor="w", pady=2)
        ttk.Label(
            navigation,
            text="When enabled, yaw stays aligned to world-up Y and pitch rotates around the camera's right axis, preventing camera roll. WASD stays level; Space/C moves along world-up. Disabled by default; when off, rotation remains screen-relative.",
            wraplength=440,
        ).pack(anchor="w", pady=(0, 3))

        self._axis_view_label = ttk.Label(navigation, text="4D axis viewpoints (Fractal mode)")
        self._axis_view_label.pack(anchor="w", pady=(5, 2))
        axis_row = ttk.Frame(navigation)
        self._axis_view_row = axis_row
        axis_row.pack(fill="x", pady=(0, 2))
        axis_viewpoints = (
            ("+X  (1,0,0,0)", (1.0, 0.0, 0.0, 0.0)),
            ("+Y  (0,1,0,0)", (0.0, 1.0, 0.0, 0.0)),
            ("+Z  (0,0,1,0)", (0.0, 0.0, 1.0, 0.0)),
            ("+W  (0,0,0,1)", (0.0, 0.0, 0.0, 1.0)),
        )
        for label, axis_point in axis_viewpoints:
            ttk.Button(
                axis_row, text=label,
                command=lambda point=axis_point: self._teleport_to_axis_point(point),
            ).pack(side="left", fill="x", expand=True, padx=1)
        self._axis_view_help = ttk.Label(
            navigation,
            text=(
                "Moves the camera to the selected unit-axis point in 4D and turns it toward the origin. "
                "For diagonal views, hold multiple function keys together: F1+F2 faces the normalized "
                "(+X,+Y) direction; F1+F2+F3+F4 faces the 4D diagonal. All 15 non-empty combinations "
                "of the four positive axes are supported."
            ),
            wraplength=440,
        )
        self._axis_view_help.pack(anchor="w", pady=(0, 3))

        observer = self._create_collapsible_section(parent, "Observer sphere", expanded=False)
        ttk.Checkbutton(
            observer, text="Show the user as a small sphere", variable=self.user_sphere_enabled_var,
            command=self._publish_world_interaction_settings,
        ).pack(anchor="w", pady=2)
        color_row = ttk.Frame(observer); color_row.pack(fill="x", pady=2)
        self._user_sphere_color_row = color_row
        ttk.Label(color_row, text="Sphere color", width=22).pack(side="left")
        self._user_sphere_color_swatch = tk.Label(color_row, text="", width=8, relief="groove")
        self._user_sphere_color_swatch.pack(side="left", padx=(0, 6))
        ttk.Button(color_row, text="Choose color…", command=self._choose_user_sphere_color).pack(side="left")
        self._user_sphere_radius_row = self._make_plain_slider(
            observer, "Sphere radius", self.user_sphere_radius_var, 0.01, 0.18,
            self._publish_world_interaction_settings,
        )
        self._user_sphere_distance_row = self._make_plain_slider(
            observer, "Distance behind camera", self.user_sphere_distance_var, 0.02, 0.35,
            self._publish_world_interaction_settings,
        )
        self._user_sphere_description = ttk.Label(
            observer,
            text="The sphere follows behind the camera and is never visible to primary camera rays. It remains available to secondary reflection and shadow rays. Keep its radius small relative to the fractal.",
            wraplength=440,
        )
        self._user_sphere_description.pack(anchor="w", pady=(3, 0))

        divider = self._create_collapsible_section(parent, "Half-space divider", expanded=False)
        self._divider_enable_check = ttk.Checkbutton(
            divider, text="Enable divider plane", variable=self.divider_enabled_var,
            command=self._publish_world_interaction_settings,
        )
        self._divider_enable_check.pack(anchor="w", pady=2)
        self._divider_keep_check = ttk.Checkbutton(
            divider, text="Keep positive side (uncheck to mirror the kept half-space)",
            variable=self.divider_keep_positive_var,
            command=self._publish_world_interaction_settings,
        )
        self._divider_keep_check.pack(anchor="w", pady=2)
        self._divider_point_label = ttk.Label(divider, text="Point on plane (X, Y, Z, W)")
        self._divider_point_label.pack(anchor="w", pady=(4, 0))
        point_row = ttk.Frame(divider); point_row.pack(fill="x", pady=2)
        self._divider_point_row = point_row
        ttk.Label(point_row, text="P", width=3).pack(side="left")
        for variable, axis in zip(self.divider_point_vars, ("X", "Y", "Z", "W")):
            spin = ttk.Spinbox(point_row, from_=-3.0, to=3.0, increment=0.05, width=7, textvariable=variable)
            spin.pack(side="left", padx=2, expand=True, fill="x")
        self._divider_normal_label = ttk.Label(divider, text="Plane normal (X, Y, Z, W)")
        self._divider_normal_label.pack(anchor="w", pady=(4, 0))
        normal_row = ttk.Frame(divider); normal_row.pack(fill="x", pady=2)
        self._divider_normal_row = normal_row
        ttk.Label(normal_row, text="N", width=3).pack(side="left")
        for variable, axis in zip(self.divider_normal_vars, ("X", "Y", "Z", "W")):
            spin = ttk.Spinbox(normal_row, from_=-1.0, to=1.0, increment=0.05, width=7, textvariable=variable)
            spin.pack(side="left", padx=2, expand=True, fill="x")
        self._divider_apply_button = ttk.Button(
            divider, text="Apply plane position and normal", command=self._publish_world_interaction_settings,
        )
        self._divider_apply_button.pack(anchor="w", pady=(3, 2))
        self._divider_help = ttk.Label(
            divider,
            text="The cut is a clipping boundary, not a rendered surface: primary, shadow, reflection, and refraction rays stop at or skip the excluded side. The normal is normalized when applied.",
            wraplength=440,
        )
        self._divider_help.pack(anchor="w", pady=(2, 0))
        self._refresh_world_interaction_controls()

    def _make_plain_slider(self, parent, label, variable, minimum, maximum, callback):
        row = ttk.Frame(parent); row.pack(fill="x", pady=1)
        ttk.Label(row, text=label, width=22).pack(side="left")
        ttk.Scale(row, from_=minimum, to=maximum, variable=variable,
                  command=lambda _v: callback()).pack(side="left", fill="x", expand=True, padx=(4, 7))
        value_label = ttk.Label(row, width=6, anchor="e")
        value_label.pack(side="right")
        row.value_label = value_label
        return row

    def _choose_user_sphere_color(self):
        rgb, _hex = colorchooser.askcolor(
            color=color_to_hex(self.user_sphere_color), parent=self.window, title="Choose observer-sphere color"
        )
        if rgb is not None:
            self.user_sphere_color = tuple(float(channel) / 255.0 for channel in rgb)
            self._publish_world_interaction_settings()

    def _user_sphere_has_reflection_path(self):
        def reflects(material_mode, strength):
            if material_mode == "Glass":
                return True  # Glass retains its Fresnel reflection even at full transmission.
            return material_mode in ("Metallic", "Dielectric", "Mirror") and strength > 0.001

        if OBJECT_MODE == "Multi-Object Scene":
            object_reflection = any(
                reflects(
                    MATERIAL_MODE if obj.get("material", "Global") == "Global" else obj.get("material"),
                    METALLIC_REFLECTION_STRENGTH if obj.get("material", "Global") == "Global"
                    else float(obj.get("reflection_strength", 0.0)),
                )
                for obj in SCENE_OBJECTS
            )
        else:
            object_reflection = reflects(MATERIAL_MODE, METALLIC_REFLECTION_STRENGTH)
        floor_reflection = (
            FLOOR_ENABLED
            and FLOOR_MATERIAL_MODE in ("Metallic", "Mirror")
            and FLOOR_REFLECTION_STRENGTH > 0.001
        )
        return object_reflection or floor_reflection

    def _refresh_world_interaction_controls(self):
        if hasattr(self, "_user_sphere_color_swatch"):
            self._user_sphere_color_swatch.configure(bg=color_to_hex(self.user_sphere_color))
            self._user_sphere_radius_row.value_label.configure(text=f"{self.user_sphere_radius_var.get():.3f}")
            self._user_sphere_distance_row.value_label.configure(text=f"{self.user_sphere_distance_var.get():.3f}")
            observer_enabled = bool(self.user_sphere_enabled_var.get())
            color_is_used = observer_enabled and self._user_sphere_has_reflection_path()
            if color_is_used:
                if not self._user_sphere_color_row.winfo_manager():
                    self._user_sphere_color_row.pack(before=self._user_sphere_description, fill="x", pady=2)
            elif self._user_sphere_color_row.winfo_manager():
                self._user_sphere_color_row.pack_forget()
            for row in (self._user_sphere_radius_row, self._user_sphere_distance_row):
                if observer_enabled:
                    if not row.winfo_manager():
                        row.pack(before=self._user_sphere_description, fill="x", pady=2)
                elif row.winfo_manager():
                    row.pack_forget()
        if hasattr(self, "_divider_enable_check"):
            divider_enabled = bool(self.divider_enabled_var.get())
            divider_details = (
                self._divider_keep_check, self._divider_point_label, self._divider_point_row,
                self._divider_normal_label, self._divider_normal_row, self._divider_apply_button,
            )
            if divider_enabled:
                if not self._divider_help.winfo_manager():
                    self._divider_help.pack(anchor="w", pady=(2, 0))
                for widget in divider_details:
                    if not widget.winfo_manager():
                        widget.pack(before=self._divider_help, fill="x", pady=2)
            else:
                for widget in (*divider_details, self._divider_help):
                    if widget.winfo_manager():
                        widget.pack_forget()
        if hasattr(self, "_axis_view_row"):
            visible = OBJECT_MODE == "Fractal"
            axis_details = (self._axis_view_label, self._axis_view_row)
            if visible:
                if not self._axis_view_help.winfo_manager():
                    self._axis_view_help.pack(anchor="w", pady=(0, 3))
                for widget in axis_details:
                    if not widget.winfo_manager():
                        widget.pack(before=self._axis_view_help, fill="x", pady=2)
            else:
                for widget in (*axis_details, self._axis_view_help):
                    if widget.winfo_manager():
                        widget.pack_forget()

    def _publish_world_interaction_settings(self):
        global WORLD_UP_LOCK, USER_SPHERE_ENABLED, USER_SPHERE_COLOR, USER_SPHERE_RADIUS, USER_SPHERE_DISTANCE
        global DIVIDER_ENABLED, DIVIDER_POINT, DIVIDER_NORMAL, DIVIDER_KEEP_POSITIVE
        WORLD_UP_LOCK = bool(self.world_up_lock_var.get())
        USER_SPHERE_ENABLED = bool(self.user_sphere_enabled_var.get())
        USER_SPHERE_COLOR = tuple(max(0.0, min(1.0, float(c))) for c in self.user_sphere_color)
        USER_SPHERE_RADIUS = max(0.01, min(0.18, float(self.user_sphere_radius_var.get())))
        USER_SPHERE_DISTANCE = max(0.02, min(0.35, float(self.user_sphere_distance_var.get())))
        DIVIDER_ENABLED = bool(self.divider_enabled_var.get())
        DIVIDER_KEEP_POSITIVE = bool(self.divider_keep_positive_var.get())
        try:
            point = tuple(max(-3.0, min(3.0, float(v.get()))) for v in self.divider_point_vars)
            normal = np.asarray([max(-1.0, min(1.0, float(v.get()))) for v in self.divider_normal_vars], dtype=np.float64)
        except (ValueError, TypeError, tk.TclError):
            self.status.set("Divider point/normal must contain finite numeric values.")
            return
        if not all(math.isfinite(v) for v in point) or not np.isfinite(normal).all():
            self.status.set("Divider point/normal must contain finite numeric values.")
            return
        norm = float(np.linalg.norm(normal))
        if norm < 1e-8:
            normal = np.asarray((0.0, 1.0, 0.0, 0.0), dtype=np.float64)
            for variable, value in zip(self.divider_normal_vars, normal):
                variable.set(float(value))
            norm = 1.0
        normal /= norm
        DIVIDER_POINT = tuple(float(v) for v in point)
        DIVIDER_NORMAL = tuple(float(v) for v in normal)
        for variable, value in zip(self.divider_point_vars, DIVIDER_POINT):
            variable.set(value)
        for variable, value in zip(self.divider_normal_vars, DIVIDER_NORMAL):
            variable.set(value)
        self._refresh_world_interaction_controls()
        self.settings_changed = True

    def _build_light_controls(self, parent):
        group = self._create_collapsible_section(parent, "Live 4D light position", expanded=False)
        ttk.Label(
            group,
            text="Move the light in x, y, z, and w. Right-click light dragging in the viewport still works.",
            wraplength=440,
        ).pack(anchor="w", pady=(0, 5))
        for index, axis in enumerate(("X", "Y", "Z", "W")):
            row = ttk.Frame(group)
            row.pack(fill="x", pady=2)
            ttk.Label(row, text=axis, width=5).pack(side="left")
            ttk.Scale(
                row, from_=-4.0, to=4.0, variable=self.light_position_vars[index],
                command=lambda value, i=index: self._on_live_light_change(i, value),
            ).pack(side="left", fill="x", expand=True, padx=(4, 7))
            value_label = ttk.Label(row, width=7, anchor="e")
            value_label.pack(side="right")
            self._light_value_labels.append(value_label)
        self._update_light_labels()

    def _build_bookmark_controls(self, parent):
        group = ttk.LabelFrame(parent, text="Viewpoint bookmarks (optional)", padding=8)
        group.pack(fill="x", expand=False, pady=(0, 2))
        ttk.Label(
            group,
            text=f"Saved separately in: {BOOKMARK_FILE}",
            wraplength=480,
        ).pack(anchor="w", pady=(0, 4))

        name_row = ttk.Frame(group)
        name_row.pack(fill="x", pady=2)
        ttk.Label(name_row, text="New bookmark name", width=19).pack(side="left")
        ttk.Entry(name_row, textvariable=self.bookmark_name_var).pack(side="left", fill="x", expand=True)
        ttk.Button(name_row, text="Save viewpoint", command=self.save_current_bookmark).pack(side="left", padx=(6, 0))

        select_row = ttk.Frame(group)
        select_row.pack(fill="x", pady=(5, 2))
        ttk.Label(select_row, text="Saved viewpoints", width=19).pack(side="left")
        self.bookmark_combo = ttk.Combobox(
            select_row, textvariable=self.bookmark_var, state="readonly", values=(),
        )
        self.bookmark_combo.pack(side="left", fill="x", expand=True)
        self.bookmark_combo.bind("<<ComboboxSelected>>", self._on_bookmark_selected)

        notes_row = ttk.Frame(group)
        notes_row.pack(fill="x", pady=(4, 0))
        ttk.Label(notes_row, text="Description / tags", width=19).pack(side="left")
        ttk.Entry(notes_row, textvariable=self.bookmark_notes_var).pack(side="left", fill="x", expand=True)

        actions = ttk.Frame(group)
        actions.pack(fill="x", pady=(4, 0))
        ttk.Button(actions, text="Teleport (view + settings)", command=self.teleport_to_bookmark).pack(side="left", padx=(0, 4))
        ttk.Button(actions, text="Apply settings only", command=self.apply_bookmark_settings).pack(side="left", padx=4)
        ttk.Button(actions, text="Delete", command=self.delete_selected_bookmark).pack(side="right")
        ttk.Button(
            group,
            text="Load view + settings from screenshot…",
            command=self.load_screenshot_metadata,
        ).pack(anchor="w", pady=(7, 0))

    # ----- Live controls --------------------------------------------------

    def _update_metallic_controls(self, _value=None):
        if self._metallic_strength_label is not None:
            self._metallic_strength_label.configure(text=f"{self.metallic_reflection_var.get():.2f}")
        if self._metallic_glossiness_label is not None:
            self._metallic_glossiness_label.configure(text=f"{self.metallic_glossiness_var.get():.0f}")
        if self._detail_scale_label is not None:
            self._detail_scale_label.configure(text=f"{DETAIL_SCALE:.3g}")
        if self._roughness_label is not None:
            self._roughness_label.configure(text=f"{self.material_roughness_var.get():.2f}")
        if self._ior_label is not None:
            self._ior_label.configure(text=f"{self.material_ior_var.get():.2f}")
        if self._smooth_scale_label is not None:
            self._smooth_scale_label.configure(text=f"{self.smooth_color_scale_var.get():.2f}")
        if hasattr(self, "_max_bounces_label"):
            self._max_bounces_label.configure(text=str(max(1, min(16, int(round(self.max_optical_bounces_var.get()))))))

    def _update_light_labels(self):
        for index, label in enumerate(self._light_value_labels):
            label.configure(text=f"{self.light_position_vars[index].get():+.2f}")

    def _refresh_color_preview(self):
        if self._color_swatch is not None:
            hex_color = color_to_hex(self.selected_color)
            self._color_swatch.configure(
                background=hex_color,
                foreground=("black" if sum(self.selected_color) > 1.55 else "white"),
                text=f"Tint {hex_color.upper()}",
            )
        if self._wheel_canvas is not None:
            self._wheel_canvas.delete("selection")
            red, green, blue = self.selected_color
            hue, saturation, _value = colorsys.rgb_to_hsv(red, green, blue)
            radius = (self.wheel_size - 1) / 2.0 - 2.0
            center = (self.wheel_size - 1) / 2.0
            marker_radius = radius * saturation
            x = center + math.cos(hue * 2 * math.pi) * marker_radius
            y = center - math.sin(hue * 2 * math.pi) * marker_radius
            self._wheel_canvas.create_oval(x - 6, y - 6, x + 6, y + 6, outline="white", width=3, tags="selection")
            self._wheel_canvas.create_oval(x - 5, y - 5, x + 5, y + 5, outline="black", width=1, tags="selection")

    def _on_color_wheel_click(self, event):
        center = (self.wheel_size - 1) / 2.0
        dx, dy = event.x - center, center - event.y
        radius = (self.wheel_size - 1) / 2.0 - 2.0
        distance = math.hypot(dx, dy)
        if distance > radius:
            return
        hue = (math.atan2(dy, dx) / (2.0 * math.pi)) % 1.0
        saturation = min(1.0, distance / radius)
        self.selected_color = colorsys.hsv_to_rgb(hue, saturation, 1.0)
        self._sync_channel_vars()
        self._refresh_color_preview()
        self._publish_live_material()

    def _choose_exact_color(self):
        rgb, _hex = colorchooser.askcolor(
            color=color_to_hex(self.selected_color), parent=self.window, title="Choose fractal tint"
        )
        if rgb is not None:
            self.selected_color = tuple(float(channel) / 255.0 for channel in rgb)
            self._sync_channel_vars()
            self._refresh_color_preview()
            self._publish_live_material()

    def _sync_channel_vars(self):
        for variable, channel in zip(self.color_channel_vars, self.selected_color):
            variable.set(float(channel))

    def _on_color_channel_change(self, index, value):
        channels = list(self.selected_color)
        try:
            channels[index] = max(0.0, min(1.0, float(value)))
        except (ValueError, TypeError):
            return
        self.selected_color = tuple(channels)
        self._refresh_color_preview()
        self._publish_live_material()

    def _on_live_material_change(self, _event_or_value=None):
        previous_context = (
            MATERIAL_MODE, METALLIC_ENABLED, MULTI_BOUNCE_ENABLED, COLOR_MODE,
            SMOOTH_ESCAPE_COLORING, DISTANCE_ESTIMATION_ENABLED, ESCAPE_THRESHOLD_MODE,
        )
        self._publish_live_material()
        self._update_metallic_controls()
        current_context = (
            MATERIAL_MODE, METALLIC_ENABLED, MULTI_BOUNCE_ENABLED, COLOR_MODE,
            SMOOTH_ESCAPE_COLORING, DISTANCE_ESTIMATION_ENABLED, ESCAPE_THRESHOLD_MODE,
        )
        if current_context != previous_context:
            self._update_contextual_controls()

    def _publish_live_material(self):
        global COLOR_MODE, CUSTOM_COLOR, ANTI_ALIASING, METALLIC_ENABLED
        global METALLIC_REFLECTION_STRENGTH, METALLIC_GLOSSINESS, DETAIL_SCALE
        global MATERIAL_MODE, MATERIAL_ROUGHNESS, MATERIAL_IOR, MATERIAL_TRANSMISSION
        global GLASS_PATH_STEPS, GLASS_ITERATION_CAP, MULTI_BOUNCE_ENABLED, MAX_OPTICAL_BOUNCES
        global SMOOTH_ESCAPE_COLORING, SMOOTH_COLOR_SCALE, DISTANCE_ESTIMATION_ENABLED, DISTANCE_ESTIMATION_HIT_THRESHOLD
        global ESCAPE_THRESHOLD_MODE, PALETTE_STYLE, GHOST_PALETTE_STYLE
        selected_mode = self.color_mode_var.get()
        if selected_mode in COLOR_MODE_IDS:
            COLOR_MODE = selected_mode
        threshold_mode = self.escape_threshold_var.get()
        ESCAPE_THRESHOLD_MODE = threshold_mode if threshold_mode in ESCAPE_THRESHOLD_MODE_IDS else "Fixed origin radius"
        palette = self.palette_style_var.get()
        PALETTE_STYLE = palette if palette in PALETTE_STYLE_IDS else "Classic"
        ghost_palette = self.ghost_palette_style_var.get()
        GHOST_PALETTE_STYLE = ghost_palette if ghost_palette in GHOST_PALETTE_STYLE_IDS else "Neon"
        CUSTOM_COLOR = tuple(max(0.0, min(1.0, float(c))) for c in self.selected_color)
        ANTI_ALIASING = bool(self.anti_aliasing_var.get())
        METALLIC_ENABLED = bool(self.metallic_enabled_var.get())
        METALLIC_REFLECTION_STRENGTH = max(0.0, min(3.0, float(self.metallic_reflection_var.get())))
        METALLIC_GLOSSINESS = max(8.0, min(96.0, float(self.metallic_glossiness_var.get())))
        MATERIAL_MODE = self.material_mode_var.get() if self.material_mode_var.get() in ("Standard", "Metallic", "Dielectric", "Glass", "Mirror") else "Standard"
        MATERIAL_ROUGHNESS = max(0.0, min(1.0, float(self.material_roughness_var.get())))
        MATERIAL_IOR = max(1.0, min(2.6, float(self.material_ior_var.get())))
        MATERIAL_TRANSMISSION = max(0.0, min(1.0, float(self.material_transmission_var.get())))
        GLASS_PATH_STEPS = max(12, min(192, int(round(self.glass_path_steps_var.get()))))
        GLASS_ITERATION_CAP = max(16, min(256, int(round(self.glass_iteration_cap_var.get()))))
        MULTI_BOUNCE_ENABLED = bool(self.multi_bounce_var.get())
        MAX_OPTICAL_BOUNCES = max(1, min(16, int(round(self.max_optical_bounces_var.get()))))
        SMOOTH_ESCAPE_COLORING = bool(self.smooth_escape_var.get())
        DISTANCE_ESTIMATION_ENABLED = bool(self.distance_estimation_var.get())
        DISTANCE_ESTIMATION_HIT_THRESHOLD = max(0.0, min(0.05, float(self.distance_estimation_hit_threshold_var.get())))
        SMOOTH_COLOR_SCALE = max(0.05, min(20.0, float(self.smooth_color_scale_var.get())))
        DETAIL_SCALE = detail_slider_to_scale(self.detail_scale_var.get())
        if hasattr(self, "_glass_steps_label"):
            self._glass_steps_label.configure(text=str(GLASS_PATH_STEPS))
            self._glass_cap_label.configure(text=str(GLASS_ITERATION_CAP))
        if hasattr(self, "_de_hit_threshold_label"):
            self._de_hit_threshold_label.configure(text=f"{DISTANCE_ESTIMATION_HIT_THRESHOLD:.4f}")
        if "SMOOTH_COLOR_SCALE" in self.entries:
            entry = self.entries["SMOOTH_COLOR_SCALE"]
            if entry != self.window.focus_get():
                entry.delete(0, tk.END)
                entry.insert(0, f"{SMOOTH_COLOR_SCALE:.3f}")
        if "DETAIL_SCALE" in self.entries:
            entry = self.entries["DETAIL_SCALE"]
            if entry != self.window.focus_get():
                entry.delete(0, tk.END)
                entry.insert(0, f"{DETAIL_SCALE:.3f}")
        FIXED_UNIFORMS.update(build_fixed_uniforms())
        self._publish_world_interaction_settings()
        if not self._applying_preset:
            self.material_preset_var.set("Custom")
        self.settings_changed = True

    def _on_live_light_change(self, _index, _value):
        self._update_light_labels()
        self.light_position_changed = True

    def _apply_material_preset(self, _event=None):
        preset = MATERIAL_PRESETS.get(self.material_preset_var.get())
        if preset is None:
            return
        self.selected_color = tuple(preset["color"])
        self._sync_channel_vars()
        self.metallic_enabled_var.set(True)
        self.metallic_reflection_var.set(float(preset["strength"]))
        self.metallic_glossiness_var.set(float(preset["glossiness"]))
        self.detail_scale_var.set(detail_scale_to_slider(float(preset["detail_scale"])))
        self.material_mode_var.set(preset.get("mode", "Metallic"))
        self.material_roughness_var.set(float(preset.get("roughness", 0.18)))
        self._refresh_color_preview()
        self._update_metallic_controls()
        self._applying_preset = True
        self._publish_live_material()
        self._applying_preset = False
        self._update_contextual_controls()
        self.material_preset_var.set(next((name for name, item in MATERIAL_PRESETS.items() if item is preset), "Custom"))
        self.status.set(f"Applied {self.material_preset_var.get()} material preset live.")

    # ----- Form state / numeric settings ---------------------------------

    def _sync_controls_from_globals(self, light_position=None):
        for name, entry in self.entries.items():
            entry.delete(0, tk.END)
            entry.insert(0, str(globals()[name]))
        self.color_mode_var.set(COLOR_MODE)
        self.escape_threshold_var.set(ESCAPE_THRESHOLD_MODE)
        self.palette_style_var.set(PALETTE_STYLE)
        self.ghost_palette_style_var.set(GHOST_PALETTE_STYLE)
        self.world_up_lock_var.set(WORLD_UP_LOCK)
        self.user_sphere_enabled_var.set(USER_SPHERE_ENABLED)
        self.user_sphere_radius_var.set(USER_SPHERE_RADIUS)
        self.user_sphere_distance_var.set(USER_SPHERE_DISTANCE)
        self.user_sphere_color = tuple(USER_SPHERE_COLOR)
        self.divider_enabled_var.set(DIVIDER_ENABLED)
        self.divider_keep_positive_var.set(DIVIDER_KEEP_POSITIVE)
        for variable, value in zip(self.divider_point_vars, DIVIDER_POINT): variable.set(float(value))
        for variable, value in zip(self.divider_normal_vars, DIVIDER_NORMAL): variable.set(float(value))
        self.anti_aliasing_var.set(ANTI_ALIASING)
        self.screenshot_relative_resolution_var.set(SCREENSHOT_RELATIVE_RESOLUTION_ENABLED)
        self.projection_mode_var.set(PROJECTION_MODE)
        self.projection_morph_var.set(PROJECTION_MORPH)
        self.projection_morph_label_var.set(self._projection_morph_description(PROJECTION_MORPH))
        self._update_projection_morph_controls()
        self.camera_dof_enabled_var.set(CAMERA_DOF_ENABLED)
        self.camera_autofocus_var.set(CAMERA_AUTOFOCUS_ENABLED)
        self.camera_zoom_var.set(CAMERA_ZOOM)
        self.focus_point_readout_var.set(f"Focus point: {CAMERA_FOCUS_POINT[0]:.2f}, {CAMERA_FOCUS_POINT[1]:.2f}")
        self.camera_focus_distance_var.set(CAMERA_FOCUS_DISTANCE)
        self.camera_aperture_radius_var.set(CAMERA_APERTURE_RADIUS)
        self.camera_dof_samples_var.set(str(CAMERA_DOF_SAMPLES))
        self.camera_lens_distortion_var.set(CAMERA_LENS_DISTORTION)
        self.camera_vignette_var.set(CAMERA_VIGNETTE)
        self.camera_chromatic_aberration_var.set(CAMERA_CHROMATIC_ABERRATION)
        self.camera_exposure_var.set(CAMERA_EXPOSURE_EV)
        self.camera_contrast_var.set(CAMERA_CONTRAST)
        self.camera_saturation_var.set(CAMERA_SATURATION)
        self.camera_tone_mapping_var.set(CAMERA_TONE_MAPPING)
        self._update_camera_lens_labels()
        self.metallic_enabled_var.set(METALLIC_ENABLED)
        self.metallic_reflection_var.set(METALLIC_REFLECTION_STRENGTH)
        self.metallic_glossiness_var.set(METALLIC_GLOSSINESS)
        self.material_mode_var.set(MATERIAL_MODE)
        self.material_roughness_var.set(MATERIAL_ROUGHNESS)
        self.material_ior_var.set(MATERIAL_IOR)
        self.material_transmission_var.set(MATERIAL_TRANSMISSION)
        self.object_mode_var.set(OBJECT_MODE)
        self.complex_function_var.set(COMPLEX_FUNCTION_EXPRESSION)
        if hasattr(self, "complex_graph_coloring_var"):
            self.complex_graph_coloring_var.set(COMPLEX_GRAPH_COLORING_MODE)
        self.scene_axis_display_var.set(SCENE_AXIS_DISPLAY)
        if hasattr(self, "ghost_overlay_var"):
            self.ghost_overlay_var.set(GHOST_OVERLAY_ENABLED)
            self.ghost_overlay_strength_var.set(GHOST_OVERLAY_STRENGTH)
            self.ghost_overlay_angle_var.set(GHOST_OVERLAY_ANGLE)
            self.ghost_overlay_ray_count_var.set(GHOST_OVERLAY_RAY_COUNT)
            self.ghost_overlay_angle_label.configure(text=f"{GHOST_OVERLAY_ANGLE:.1f}°")
            self.ghost_overlay_ray_count_label.configure(text=str(GHOST_OVERLAY_RAY_COUNT))
        if hasattr(self, "surface_glow_var"):
            self.surface_glow_var.set(SURFACE_GLOW)
        self.complex_graph_input_lines_var.set(COMPLEX_GRAPH_INPUT_LINES)
        self.complex_graph_line_detail_var.set(COMPLEX_GRAPH_LINE_DETAIL)
        if hasattr(self, "complex_graph_line_detail_label"):
            self.complex_graph_line_detail_label.configure(text=f"{COMPLEX_GRAPH_LINE_DETAIL:.1f}")
        self.fractal_type_var.set(FRACTAL_TYPE)
        for variable, value in zip(self.quaternion_z0_vars, QUATERNION_Z0): variable.set(float(value))
        for variable, value in zip(self.quaternion_c_vars, QUATERNION_C): variable.set(float(value))
        for key, values in (("QUATERNION_Z0", QUATERNION_Z0), ("QUATERNION_C", QUATERNION_C)):
            for label, value in zip(self._quaternion_value_labels.get(key, []), values):
                label.configure(text=f"{float(value):+.2f}")
        self._update_quaternion_fractal_control_visibility()
        self.geometry_radius_var.set(GEOMETRY_RADIUS)
        self.geometry_radius2_var.set(GEOMETRY_RADIUS_2)
        self.geometry_thickness_var.set(GEOMETRY_THICKNESS)
        self.menger_iterations_var.set(MENGER_ITERATIONS)
        self.glass_path_steps_var.set(GLASS_PATH_STEPS)
        self.glass_iteration_cap_var.set(GLASS_ITERATION_CAP)
        self.multi_bounce_var.set(MULTI_BOUNCE_ENABLED)
        self.max_optical_bounces_var.set(MAX_OPTICAL_BOUNCES)
        self.smooth_escape_var.set(SMOOTH_ESCAPE_COLORING)
        self.distance_estimation_var.set(DISTANCE_ESTIMATION_ENABLED)
        self.distance_estimation_hit_threshold_var.set(DISTANCE_ESTIMATION_HIT_THRESHOLD)
        self.smooth_color_scale_var.set(SMOOTH_COLOR_SCALE)
        self.detail_scale_var.set(detail_scale_to_slider(DETAIL_SCALE))
        self.preview_traversal_var.set(PREVIEW_TRAVERSAL_MODE)
        self.floor_enabled_var.set(FLOOR_ENABLED)
        self.floor_height_var.set(FLOOR_HEIGHT)
        self.floor_material_var.set(FLOOR_MATERIAL_MODE)
        self.floor_roughness_var.set(FLOOR_ROUGHNESS)
        self.floor_reflection_var.set(FLOOR_REFLECTION_STRENGTH)
        self.floor_shadows_var.set(FLOOR_SHADOWS_ENABLED)
        self.floor_color = tuple(FLOOR_COLOR)
        self._update_floor_controls()
        self.material_preset_var.set("Custom")
        self.selected_color = tuple(CUSTOM_COLOR)
        self._sync_channel_vars()
        if light_position is not None:
            for variable, value in zip(self.light_position_vars, light_position):
                variable.set(float(value))
            self.light_position_changed = False
        self._refresh_color_preview()
        self._refresh_world_interaction_controls()
        self._update_metallic_controls()
        self._update_geometry_controls()
        self._refresh_scene_object_list()
        self._update_contextual_controls()
        self._update_light_labels()

    def show(self):
        current_state = self.get_current_state() if self.get_current_state else {}
        self._sync_controls_from_globals(current_state.get("light_position"))
        self._refresh_bookmark_list()
        self.window.deiconify()
        self.window.lift()
        self.window.focus_force()

    def hide(self):
        self.window.withdraw()

    def toggle(self):
        if self.window.state() == "withdrawn":
            self.show()
        else:
            self.hide()

    def reset_defaults(self):
        if self._projection_animation_active:
            self._stop_projection_animation()
        globals()["SCREENSHOT_RELATIVE_RESOLUTION_ENABLED"] = False
        self.screenshot_relative_resolution_var.set(False)
        self._filter_settings()
        for name, entry in self.entries.items():
            entry.delete(0, tk.END)
            entry.insert(0, str(DEFAULT_SETTINGS[name]))
        globals()["PALETTE_POINT"] = (0.0, 0.0, 0.0, 0.0)
        self.color_mode_var.set(DEFAULT_APPEARANCE["COLOR_MODE"])
        self.escape_threshold_var.set(DEFAULT_APPEARANCE["ESCAPE_THRESHOLD_MODE"])
        self.palette_style_var.set(DEFAULT_APPEARANCE["PALETTE_STYLE"])
        self.ghost_palette_style_var.set(DEFAULT_APPEARANCE["GHOST_PALETTE_STYLE"])
        globals()["ESCAPE_THRESHOLD_MODE"] = DEFAULT_APPEARANCE["ESCAPE_THRESHOLD_MODE"]
        globals()["PALETTE_STYLE"] = DEFAULT_APPEARANCE["PALETTE_STYLE"]
        globals()["GHOST_PALETTE_STYLE"] = DEFAULT_APPEARANCE["GHOST_PALETTE_STYLE"]
        self.world_up_lock_var.set(DEFAULT_APPEARANCE["WORLD_UP_LOCK"])
        self.user_sphere_enabled_var.set(DEFAULT_APPEARANCE["USER_SPHERE_ENABLED"])
        self.user_sphere_radius_var.set(DEFAULT_APPEARANCE["USER_SPHERE_RADIUS"])
        self.user_sphere_distance_var.set(DEFAULT_APPEARANCE["USER_SPHERE_DISTANCE"])
        self.user_sphere_color = tuple(DEFAULT_APPEARANCE["USER_SPHERE_COLOR"])
        self.divider_enabled_var.set(DEFAULT_APPEARANCE["DIVIDER_ENABLED"])
        self.divider_keep_positive_var.set(DEFAULT_APPEARANCE["DIVIDER_KEEP_POSITIVE"])
        for variable, value in zip(self.divider_point_vars, DEFAULT_APPEARANCE["DIVIDER_POINT"]): variable.set(float(value))
        for variable, value in zip(self.divider_normal_vars, DEFAULT_APPEARANCE["DIVIDER_NORMAL"]): variable.set(float(value))
        self._publish_world_interaction_settings()
        self.projection_mode_var.set(DEFAULT_APPEARANCE["PROJECTION_MODE"])
        globals()["PROJECTION_MODE"] = DEFAULT_APPEARANCE["PROJECTION_MODE"]
        globals()["PROJECTION_MORPH"] = float(DEFAULT_APPEARANCE["PROJECTION_MORPH"])
        self.projection_morph_var.set(PROJECTION_MORPH)
        self.projection_morph_label_var.set(self._projection_morph_description(PROJECTION_MORPH))
        self._update_projection_morph_controls()
        self.camera_dof_enabled_var.set(DEFAULT_APPEARANCE["CAMERA_DOF_ENABLED"])
        self.camera_autofocus_var.set(DEFAULT_APPEARANCE["CAMERA_AUTOFOCUS_ENABLED"])
        self.camera_zoom_var.set(DEFAULT_APPEARANCE["CAMERA_ZOOM"])
        self.focus_point_readout_var.set("Focus point: center")
        self.camera_focus_distance_var.set(DEFAULT_APPEARANCE["CAMERA_FOCUS_DISTANCE"])
        self.camera_aperture_radius_var.set(DEFAULT_APPEARANCE["CAMERA_APERTURE_RADIUS"])
        self.camera_dof_samples_var.set(str(DEFAULT_APPEARANCE["CAMERA_DOF_SAMPLES"]))
        self.camera_lens_distortion_var.set(DEFAULT_APPEARANCE["CAMERA_LENS_DISTORTION"])
        self.camera_vignette_var.set(DEFAULT_APPEARANCE["CAMERA_VIGNETTE"])
        self.camera_chromatic_aberration_var.set(DEFAULT_APPEARANCE["CAMERA_CHROMATIC_ABERRATION"])
        self.camera_exposure_var.set(DEFAULT_APPEARANCE["CAMERA_EXPOSURE_EV"])
        self.camera_contrast_var.set(DEFAULT_APPEARANCE["CAMERA_CONTRAST"])
        self.camera_saturation_var.set(DEFAULT_APPEARANCE["CAMERA_SATURATION"])
        self.camera_tone_mapping_var.set(DEFAULT_APPEARANCE["CAMERA_TONE_MAPPING"])
        self._restore_camera_lens_settings(DEFAULT_APPEARANCE)
        self._update_camera_lens_labels()
        self.anti_aliasing_var.set(DEFAULT_APPEARANCE["ANTI_ALIASING"])
        self._publish_camera_lens_settings()
        self.metallic_enabled_var.set(DEFAULT_APPEARANCE["METALLIC_ENABLED"])
        self.metallic_reflection_var.set(DEFAULT_APPEARANCE["METALLIC_REFLECTION_STRENGTH"])
        self.metallic_glossiness_var.set(DEFAULT_APPEARANCE["METALLIC_GLOSSINESS"])
        self.material_mode_var.set(DEFAULT_APPEARANCE["MATERIAL_MODE"])
        self.material_roughness_var.set(DEFAULT_APPEARANCE["MATERIAL_ROUGHNESS"])
        self.material_ior_var.set(DEFAULT_APPEARANCE["MATERIAL_IOR"])
        self.material_transmission_var.set(DEFAULT_APPEARANCE["MATERIAL_TRANSMISSION"])
        self.object_mode_var.set(DEFAULT_APPEARANCE["OBJECT_MODE"])
        global COMPLEX_FUNCTION_EXPRESSION, COMPLEX_GRAPH_GLSL_BODY, COMPLEX_GRAPH_COLORING_MODE
        global SCENE_AXIS_DISPLAY, COMPLEX_GRAPH_INPUT_LINES, COMPLEX_GRAPH_LINE_DETAIL
        SCENE_AXIS_DISPLAY = DEFAULT_APPEARANCE["SCENE_AXIS_DISPLAY"]
        COMPLEX_GRAPH_INPUT_LINES = DEFAULT_APPEARANCE["COMPLEX_GRAPH_INPUT_LINES"]
        COMPLEX_GRAPH_LINE_DETAIL = DEFAULT_APPEARANCE["COMPLEX_GRAPH_LINE_DETAIL"]
        COMPLEX_FUNCTION_EXPRESSION = DEFAULT_APPEARANCE["COMPLEX_FUNCTION_EXPRESSION"]
        COMPLEX_GRAPH_GLSL_BODY = compile_complex_graph_expression(COMPLEX_FUNCTION_EXPRESSION)
        COMPLEX_GRAPH_COLORING_MODE = DEFAULT_APPEARANCE["COMPLEX_GRAPH_COLORING_MODE"]
        self.complex_function_var.set(COMPLEX_FUNCTION_EXPRESSION)
        if hasattr(self, "complex_graph_coloring_var"):
            self.complex_graph_coloring_var.set(COMPLEX_GRAPH_COLORING_MODE)
        self.scene_axis_display_var.set(SCENE_AXIS_DISPLAY)
        if hasattr(self, "ghost_overlay_var"):
            self.ghost_overlay_var.set(GHOST_OVERLAY_ENABLED)
            self.ghost_overlay_strength_var.set(GHOST_OVERLAY_STRENGTH)
            self.ghost_overlay_angle_var.set(GHOST_OVERLAY_ANGLE)
            self.ghost_overlay_ray_count_var.set(GHOST_OVERLAY_RAY_COUNT)
            self.ghost_overlay_angle_label.configure(text=f"{GHOST_OVERLAY_ANGLE:.1f}°")
            self.ghost_overlay_ray_count_label.configure(text=str(GHOST_OVERLAY_RAY_COUNT))
        if hasattr(self, "surface_glow_var"):
            self.surface_glow_var.set(SURFACE_GLOW)
        self.complex_graph_input_lines_var.set(COMPLEX_GRAPH_INPUT_LINES)
        self.complex_graph_line_detail_var.set(COMPLEX_GRAPH_LINE_DETAIL)
        if hasattr(self, "complex_graph_line_detail_label"):
            self.complex_graph_line_detail_label.configure(text=f"{COMPLEX_GRAPH_LINE_DETAIL:.1f}")
        globals()["FRACTAL_TYPE"] = DEFAULT_APPEARANCE["FRACTAL_TYPE"]
        globals()["QUATERNION_Z0"] = tuple(DEFAULT_APPEARANCE["QUATERNION_Z0"])
        globals()["QUATERNION_C"] = tuple(DEFAULT_APPEARANCE["QUATERNION_C"])
        self.fractal_type_var.set(FRACTAL_TYPE)
        for variable, value in zip(self.quaternion_z0_vars, QUATERNION_Z0): variable.set(float(value))
        for variable, value in zip(self.quaternion_c_vars, QUATERNION_C): variable.set(float(value))
        self._update_quaternion_fractal_control_visibility()
        self.geometry_radius_var.set(DEFAULT_APPEARANCE["GEOMETRY_RADIUS"])
        self.geometry_radius2_var.set(DEFAULT_APPEARANCE["GEOMETRY_RADIUS_2"])
        self.geometry_thickness_var.set(DEFAULT_APPEARANCE["GEOMETRY_THICKNESS"])
        self.menger_iterations_var.set(DEFAULT_APPEARANCE["MENGER_ITERATIONS"])
        self._publish_live_geometry()
        global SCENE_OBJECTS
        SCENE_OBJECTS = deepcopy(DEFAULT_APPEARANCE["SCENE_OBJECTS"])
        self._refresh_scene_object_list()
        self._publish_scene_objects()
        self.glass_path_steps_var.set(DEFAULT_APPEARANCE["GLASS_PATH_STEPS"])
        self.glass_iteration_cap_var.set(DEFAULT_APPEARANCE["GLASS_ITERATION_CAP"])
        self.multi_bounce_var.set(DEFAULT_APPEARANCE["MULTI_BOUNCE_ENABLED"])
        self.max_optical_bounces_var.set(DEFAULT_APPEARANCE["MAX_OPTICAL_BOUNCES"])
        self.smooth_escape_var.set(DEFAULT_APPEARANCE["SMOOTH_ESCAPE_COLORING"])
        self.distance_estimation_var.set(DEFAULT_APPEARANCE["DISTANCE_ESTIMATION_ENABLED"])
        self.distance_estimation_hit_threshold_var.set(DEFAULT_APPEARANCE["DISTANCE_ESTIMATION_HIT_THRESHOLD"])
        self.smooth_color_scale_var.set(DEFAULT_APPEARANCE["SMOOTH_COLOR_SCALE"])
        self.detail_scale_var.set(detail_scale_to_slider(DEFAULT_SETTINGS["DETAIL_SCALE"]))
        self.preview_traversal_var.set(DEFAULT_APPEARANCE["PREVIEW_TRAVERSAL_MODE"])
        self.floor_enabled_var.set(DEFAULT_APPEARANCE["FLOOR_ENABLED"])
        self.floor_height_var.set(DEFAULT_APPEARANCE["FLOOR_HEIGHT"])
        self.floor_material_var.set(DEFAULT_APPEARANCE["FLOOR_MATERIAL_MODE"])
        self.floor_roughness_var.set(DEFAULT_APPEARANCE["FLOOR_ROUGHNESS"])
        self.floor_reflection_var.set(DEFAULT_APPEARANCE["FLOOR_REFLECTION_STRENGTH"])
        self.floor_shadows_var.set(DEFAULT_APPEARANCE["FLOOR_SHADOWS_ENABLED"])
        self.floor_color = tuple(DEFAULT_APPEARANCE["FLOOR_COLOR"])
        self._update_floor_controls()
        self.selected_color = tuple(DEFAULT_APPEARANCE["CUSTOM_COLOR"])
        self._sync_channel_vars()
        self._refresh_color_preview()
        self._update_metallic_controls()
        self._publish_live_material()
        self._update_contextual_controls()
        for variable, value in zip(self.light_position_vars, create_light_position()):
            variable.set(float(value))
        self.light_position_changed = True
        self._update_light_labels()
        self.status.set("Live appearance reset; click Apply for the other defaults.")

    def apply(self):
        """Validate and commit the remaining numeric settings."""
        global COLOR_MODE, CUSTOM_COLOR, ANTI_ALIASING, METALLIC_ENABLED
        global METALLIC_REFLECTION_STRENGTH, METALLIC_GLOSSINESS, DETAIL_SCALE
        global MATERIAL_MODE, MATERIAL_ROUGHNESS, MATERIAL_IOR, MATERIAL_TRANSMISSION
        global GLASS_PATH_STEPS, GLASS_ITERATION_CAP, MULTI_BOUNCE_ENABLED, MAX_OPTICAL_BOUNCES
        global SMOOTH_ESCAPE_COLORING, SMOOTH_COLOR_SCALE, DISTANCE_ESTIMATION_ENABLED, DISTANCE_ESTIMATION_HIT_THRESHOLD
        global ESCAPE_THRESHOLD_MODE, PALETTE_STYLE, PALETTE_POINT, GHOST_PALETTE_STYLE
        global SCREENSHOT_RELATIVE_RESOLUTION_ENABLED
        try:
            values = {
                name: parse_setting(name, entry.get().strip())
                for name, entry in self.entries.items()
            }
            validate_settings(values)
            if self.color_mode_var.get() not in COLOR_MODE_IDS:
                raise ValueError("Choose a valid fractal color style.")
            if self.escape_threshold_var.get() not in ESCAPE_THRESHOLD_MODE_IDS:
                raise ValueError("Choose a valid escape-threshold mode.")
            if self.palette_style_var.get() not in PALETTE_STYLE_IDS:
                raise ValueError("Choose a valid artistic palette.")
            if self.ghost_palette_style_var.get() not in GHOST_PALETTE_STYLE_IDS:
                raise ValueError("Choose a valid ghost palette.")
        except (ValueError, OverflowError) as error:
            messagebox.showerror("Invalid settings", str(error), parent=self.window)
            return
        globals().update(values)
        SCREENSHOT_RELATIVE_RESOLUTION_ENABLED = bool(self.screenshot_relative_resolution_var.get())
        COLOR_MODE = self.color_mode_var.get()
        ESCAPE_THRESHOLD_MODE = self.escape_threshold_var.get()
        PALETTE_STYLE = self.palette_style_var.get()
        PALETTE_POINT = (float(values["PALETTE_POINT_X"]), float(values["PALETTE_POINT_Y"]), float(values["PALETTE_POINT_Z"]), float(values["PALETTE_POINT_W"]))
        GHOST_PALETTE_STYLE = self.ghost_palette_style_var.get()
        CUSTOM_COLOR = tuple(float(channel) for channel in self.selected_color)
        ANTI_ALIASING = bool(self.anti_aliasing_var.get())
        METALLIC_ENABLED = bool(self.metallic_enabled_var.get())
        METALLIC_REFLECTION_STRENGTH = float(self.metallic_reflection_var.get())
        METALLIC_GLOSSINESS = float(self.metallic_glossiness_var.get())
        self.smooth_color_scale_var.set(float(values["SMOOTH_COLOR_SCALE"]))
        MATERIAL_MODE = self.material_mode_var.get()
        MATERIAL_ROUGHNESS = float(self.material_roughness_var.get())
        MATERIAL_IOR = float(self.material_ior_var.get())
        MATERIAL_TRANSMISSION = float(self.material_transmission_var.get())
        GLASS_PATH_STEPS = max(12, min(192, int(round(self.glass_path_steps_var.get()))))
        GLASS_ITERATION_CAP = max(16, min(256, int(round(self.glass_iteration_cap_var.get()))))
        MULTI_BOUNCE_ENABLED = bool(self.multi_bounce_var.get())
        MAX_OPTICAL_BOUNCES = max(1, min(16, int(round(self.max_optical_bounces_var.get()))))
        SMOOTH_ESCAPE_COLORING = bool(self.smooth_escape_var.get())
        DISTANCE_ESTIMATION_ENABLED = bool(self.distance_estimation_var.get())
        self.distance_estimation_hit_threshold_var.set(DISTANCE_ESTIMATION_HIT_THRESHOLD)
        SMOOTH_COLOR_SCALE = float(self.smooth_color_scale_var.get())
        DETAIL_SCALE = float(values["DETAIL_SCALE"])
        self.detail_scale_var.set(detail_scale_to_slider(DETAIL_SCALE))
        self._on_preview_mode_change()
        self._publish_floor_settings()
        self._publish_world_interaction_settings()
        FIXED_UNIFORMS.update(build_fixed_uniforms())
        self.settings_changed = True
        self._update_contextual_controls()
        self._filter_settings()
        self.status.set("Settings applied; material and optical-path controls update live.")

    def update(self):
        try:
            self.root.update()
        except tk.TclError:
            pass

    def destroy(self):
        try:
            if self._filter_after_id is not None:
                try:
                    self.window.after_cancel(self._filter_after_id)
                except tk.TclError:
                    pass
                self._filter_after_id = None
            for sequence, binding_id in self._wheel_bindings:
                if binding_id:
                    self.root.unbind_all(sequence)
            self.root.destroy()
        except tk.TclError:
            pass

    # ----- Search, separate profiles, export presets, diagnostics ---------

    def _schedule_filter_settings(self, *_args):
        """Debounce search edits; repeated full-frame repacks cause visible flicker."""
        if self._filter_after_id is not None:
            try:
                self.window.after_cancel(self._filter_after_id)
            except tk.TclError:
                pass
        try:
            self._filter_after_id = self.window.after(70, self._run_scheduled_filter)
        except tk.TclError:
            self._filter_after_id = None

    def _run_scheduled_filter(self):
        self._filter_after_id = None
        self._filter_settings()

    @staticmethod
    def _restore_pack_order(widgets):
        """Restore order among currently packed siblings without rebuilding them."""
        visible = [widget for widget in widgets if widget.winfo_manager() == "pack"]
        for index in range(len(visible) - 2, -1, -1):
            try:
                visible[index].pack_configure(before=visible[index + 1])
            except tk.TclError:
                # A concurrently destroyed widget should not break a search/scroll event.
                continue

    def _filter_settings(self, *_args):
        query = self.search_var.get().strip().casefold()
        if not hasattr(self, "_setting_rows"):
            return

        # Search temporarily expands matching sections. Preserve and restore the
        # user's previous accordion state when the search field is cleared.
        if query and not self._last_filter_query:
            self._presearch_expansion_states = {
                title: bool(section["expanded"])
                for title, section in self._collapsible_sections.items()
            }
        clear_search = bool(self._last_filter_query) and not query
        self._last_filter_query = query

        # First update individual settings rows. Restore each section's original
        # child order after previously hidden rows become visible again.
        for section_title, names in self._section_matching.items():
            for name in names:
                row = self._setting_rows[name]
                matched = self._settings_context_allows(name) and (
                    not query
                    or query in name.casefold()
                    or query in section_title.casefold()
                )
                if matched:
                    if row.winfo_manager() != "pack":
                        row.pack(fill="x", pady=3)
                else:
                    if row.winfo_manager() == "pack":
                        row.pack_forget()
            section = self._collapsible_sections.get(section_title)
            context_names = [name for name in names if self._settings_context_allows(name)]
            visible = bool(context_names) and (
                not query or any(
                    query in name.casefold() or query in section_title.casefold()
                    for name in context_names
                )
            )
            if section is not None:
                container = section["container"]
                if visible:
                    if query:
                        self._set_collapsible_section_state(section_title, True)
                    if container.winfo_manager() != "pack":
                        container.pack(fill="x", expand=True, pady=4)
                elif container.winfo_manager() == "pack":
                    container.pack_forget()
            self._restore_pack_order([self._setting_rows[name] for name in names])

        special_sections = {
            "World floor": ("floor", "ground", "plane", "material", "mirror", "metallic", "color", "roughness", "height"),
            "Quick preview traversal": ("preview", "quick", "step", "length", "ray", "speed", "quality"),
            "Test geometry preview": ("geometry", "object", "scene", "multiple", "sphere", "cube", "torus", "clifford", "menger", "sponge", "radius", "radii", "thickness", "shell", "hollow", "4d", "position", "move", "complex", "function", "graph"),
            "Live material editor": ("material", "metal", "metallic", "mirror", "glass", "dielectric", "rough", "reflection", "ior", "transmission", "color", "tint", "smooth", "escape", "distance", "orbit", "anti-aliasing", "fractal", "quaternion", "mandelbrot", "julia", "z0", "initial quaternion", "parameter c"),
            "Camera & lens": ("camera", "lens", "depth of field", "dof", "focus", "aperture", "bokeh", "exposure", "vignette", "chromatic", "aberration", "distortion", "tone mapping", "contrast", "saturation"),
            "Live 4D light position": ("light", "position", "illumination", "shadow"),
        }
        for title, terms in special_sections.items():
            section = self._collapsible_sections.get(title)
            if section is None:
                continue
            context_visible = not (title == "Test geometry preview" and OBJECT_MODE == "Fractal")
            visible = context_visible and (
                not query or any(term in query or query in term for term in terms)
            )
            container = section["container"]
            if visible:
                if query:
                    self._set_collapsible_section_state(title, True)
                if container.winfo_manager() != "pack":
                    container.pack(fill="x", expand=True, pady=4)
            elif container.winfo_manager() == "pack":
                container.pack_forget()

        if clear_search:
            for title, was_expanded in self._presearch_expansion_states.items():
                if title in self._collapsible_sections:
                    self._set_collapsible_section_state(title, was_expanded)
            self._presearch_expansion_states.clear()

        # Re-establish the stable document order after any show/hide operations.
        self._restore_pack_order(self._scroll_child_order)

    def _build_profile_controls(self, parent):
        group = ttk.LabelFrame(parent, text="Separate material and rendering profiles", padding=7)
        group.pack(fill="x", pady=(0, 5))
        row = ttk.Frame(group); row.pack(fill="x", pady=2)
        ttk.Label(row, text="Profile name", width=18).pack(side="left")
        self.profile_name_var = tk.StringVar(value="My profile")
        ttk.Entry(row, textvariable=self.profile_name_var).pack(side="left", fill="x", expand=True)
        actions = ttk.Frame(group); actions.pack(fill="x", pady=2)
        ttk.Button(actions, text="Save material", command=lambda: self.save_profile("material")).pack(side="left", padx=(0, 4))
        ttk.Button(actions, text="Load material", command=lambda: self.load_profile("material")).pack(side="left", padx=4)
        ttk.Button(actions, text="Save rendering", command=lambda: self.save_profile("render")).pack(side="left", padx=4)
        ttk.Button(actions, text="Load rendering", command=lambda: self.load_profile("render")).pack(side="left", padx=4)
        ttk.Label(group, text="Material profiles and rendering-quality/settings profiles use separate JSON files. Viewpoint bookmarks remain separate.", wraplength=480).pack(anchor="w", pady=(3, 0))
        export = ttk.LabelFrame(parent, text="Reproducible export presets", padding=7)
        export.pack(fill="x", pady=(0, 5))
        export_row = ttk.Frame(export); export_row.pack(fill="x")
        ttk.Label(export_row, text="Preset name", width=18).pack(side="left")
        ttk.Entry(export_row, textvariable=self.export_profile_name_var).pack(side="left", fill="x", expand=True)
        ttk.Button(export_row, text="Save current export settings", command=self.save_export_preset).pack(side="left", padx=(6, 0))
        load_row = ttk.Frame(export); load_row.pack(fill="x", pady=(4, 0))
        self.export_profile_combo = ttk.Combobox(load_row, textvariable=self.export_profile_var, state="readonly", values=())
        self.export_profile_combo.pack(side="left", fill="x", expand=True)
        ttk.Button(load_row, text="Load preset", command=self.load_export_preset).pack(side="left", padx=(6, 0))
        self._refresh_export_presets()

    def _profile_path(self, kind):
        return MATERIAL_PROFILE_FILE if kind == "material" else RENDER_PROFILE_FILE

    def _read_profiles(self, kind):
        path = self._profile_path(kind)
        if not path.exists():
            return {}
        try:
            payload = json.loads(path.read_text(encoding="utf-8"))
            profiles = payload.get("profiles", {}) if isinstance(payload, dict) else {}
            return profiles if isinstance(profiles, dict) else {}
        except (OSError, json.JSONDecodeError):
            return {}

    def _write_profiles(self, kind, profiles):
        path = self._profile_path(kind)
        path.parent.mkdir(parents=True, exist_ok=True)
        tmp = path.with_suffix(path.suffix + ".tmp")
        tmp.write_text(json.dumps({"version": 1, "profiles": profiles}, indent=2, ensure_ascii=False), encoding="utf-8")
        tmp.replace(path)

    def _current_material_profile(self):
        return {
            "COLOR_MODE": COLOR_MODE, "CUSTOM_COLOR": list(CUSTOM_COLOR),
            "PALETTE_STYLE": PALETTE_STYLE, "GHOST_PALETTE_STYLE": GHOST_PALETTE_STYLE,
            "ESCAPE_THRESHOLD_MODE": ESCAPE_THRESHOLD_MODE,
            "ANTI_ALIASING": ANTI_ALIASING, "METALLIC_ENABLED": METALLIC_ENABLED,
            "METALLIC_REFLECTION_STRENGTH": METALLIC_REFLECTION_STRENGTH,
            "METALLIC_GLOSSINESS": METALLIC_GLOSSINESS, "MATERIAL_MODE": MATERIAL_MODE,
            "MATERIAL_ROUGHNESS": MATERIAL_ROUGHNESS, "MATERIAL_IOR": MATERIAL_IOR,
            "MATERIAL_TRANSMISSION": MATERIAL_TRANSMISSION,
            "GLASS_PATH_STEPS": GLASS_PATH_STEPS, "GLASS_ITERATION_CAP": GLASS_ITERATION_CAP,
            "MULTI_BOUNCE_ENABLED": MULTI_BOUNCE_ENABLED, "MAX_OPTICAL_BOUNCES": MAX_OPTICAL_BOUNCES,
            "SMOOTH_ESCAPE_COLORING": SMOOTH_ESCAPE_COLORING,
            "SMOOTH_COLOR_SCALE": SMOOTH_COLOR_SCALE, "DETAIL_SCALE": DETAIL_SCALE,
            "DISTANCE_ESTIMATION_ENABLED": DISTANCE_ESTIMATION_ENABLED,
            "DISTANCE_ESTIMATION_HIT_THRESHOLD": DISTANCE_ESTIMATION_HIT_THRESHOLD,
            "SCENE_OBJECTS": deepcopy(SCENE_OBJECTS),
            "PREVIEW_TRAVERSAL_MODE": PREVIEW_TRAVERSAL_MODE,
            "FLOOR_ENABLED": FLOOR_ENABLED, "FLOOR_HEIGHT": FLOOR_HEIGHT,
            "FLOOR_COLOR": list(FLOOR_COLOR), "FLOOR_MATERIAL_MODE": FLOOR_MATERIAL_MODE,
            "FLOOR_ROUGHNESS": FLOOR_ROUGHNESS, "FLOOR_REFLECTION_STRENGTH": FLOOR_REFLECTION_STRENGTH,
            "FLOOR_SHADOWS_ENABLED": FLOOR_SHADOWS_ENABLED,
        }

    def save_profile(self, kind):
        name = self.profile_name_var.get().strip()
        if not name:
            messagebox.showwarning("Profile name required", "Enter a profile name.", parent=self.window); return
        path = self._profile_path(kind)
        profiles = self._read_profiles(kind)
        if kind == "material":
            data = self._current_material_profile()
        else:
            data = {key: globals()[key] for key in SETTING_NAMES}
            data.update(camera_lens_settings_snapshot())
            data["PROJECTION_MODE"] = PROJECTION_MODE
            data["PROJECTION_MORPH"] = PROJECTION_MORPH
            data.update({"OBJECT_MODE": OBJECT_MODE,
                         "COMPLEX_FUNCTION_EXPRESSION": COMPLEX_FUNCTION_EXPRESSION,
                         "COMPLEX_GRAPH_COLORING_MODE": COMPLEX_GRAPH_COLORING_MODE,
                         "SCENE_AXIS_DISPLAY": SCENE_AXIS_DISPLAY,
                         "COMPLEX_GRAPH_INPUT_LINES": COMPLEX_GRAPH_INPUT_LINES,
                         "COMPLEX_GRAPH_LINE_DETAIL": COMPLEX_GRAPH_LINE_DETAIL,
                         "GHOST_OVERLAY_ENABLED": GHOST_OVERLAY_ENABLED,
                         "GHOST_OVERLAY_STRENGTH": GHOST_OVERLAY_STRENGTH,
                         "GHOST_OVERLAY_ANGLE": GHOST_OVERLAY_ANGLE,
                         "GHOST_OVERLAY_RAY_COUNT": GHOST_OVERLAY_RAY_COUNT,
                         "SURFACE_GLOW": SURFACE_GLOW,
                         "GEOMETRY_RADIUS": GEOMETRY_RADIUS,
                         "GEOMETRY_RADIUS_2": GEOMETRY_RADIUS_2, "GEOMETRY_THICKNESS": GEOMETRY_THICKNESS,
                         "MENGER_ITERATIONS": MENGER_ITERATIONS, "SCENE_OBJECTS": deepcopy(SCENE_OBJECTS),
                         "MULTI_BOUNCE_ENABLED": MULTI_BOUNCE_ENABLED, "MAX_OPTICAL_BOUNCES": MAX_OPTICAL_BOUNCES})
            data["SMOOTH_COLOR_SCALE"] = SMOOTH_COLOR_SCALE
            data["DETAIL_SCALE"] = DETAIL_SCALE
            data["DISTANCE_ESTIMATION_ENABLED"] = DISTANCE_ESTIMATION_ENABLED
            data["DISTANCE_ESTIMATION_HIT_THRESHOLD"] = DISTANCE_ESTIMATION_HIT_THRESHOLD
            data["ESCAPE_RADIUS_SQUARED"] = ESCAPE_RADIUS_SQUARED
            data.update({
                "PREVIEW_TRAVERSAL_MODE": PREVIEW_TRAVERSAL_MODE,
                "FLOOR_ENABLED": FLOOR_ENABLED, "FLOOR_HEIGHT": FLOOR_HEIGHT,
                "FLOOR_COLOR": list(FLOOR_COLOR), "FLOOR_MATERIAL_MODE": FLOOR_MATERIAL_MODE,
                "FLOOR_ROUGHNESS": FLOOR_ROUGHNESS, "FLOOR_REFLECTION_STRENGTH": FLOOR_REFLECTION_STRENGTH,
                "FLOOR_SHADOWS_ENABLED": FLOOR_SHADOWS_ENABLED,
                "ESCAPE_THRESHOLD_MODE": ESCAPE_THRESHOLD_MODE,
                "FRACTAL_TYPE": FRACTAL_TYPE,
                "QUATERNION_Z0": list(QUATERNION_Z0), "QUATERNION_C": list(QUATERNION_C),
                "PALETTE_STYLE": PALETTE_STYLE, "GHOST_PALETTE_STYLE": GHOST_PALETTE_STYLE,
                "WORLD_UP_LOCK": WORLD_UP_LOCK,
                "USER_SPHERE_ENABLED": USER_SPHERE_ENABLED, "USER_SPHERE_COLOR": list(USER_SPHERE_COLOR),
                "USER_SPHERE_RADIUS": USER_SPHERE_RADIUS, "USER_SPHERE_DISTANCE": USER_SPHERE_DISTANCE,
                "DIVIDER_ENABLED": DIVIDER_ENABLED, "DIVIDER_POINT": list(DIVIDER_POINT),
                "DIVIDER_NORMAL": list(DIVIDER_NORMAL), "DIVIDER_KEEP_POSITIVE": DIVIDER_KEEP_POSITIVE,
            })
        profiles[name] = data
        try:
            self._write_profiles(kind, profiles)
        except OSError as error:
            messagebox.showerror("Could not save profile", str(error), parent=self.window); return
        self.status.set(f'Saved {kind} profile "{name}" to {path}.')

    def load_profile(self, kind):
        profiles = self._read_profiles(kind)
        if not profiles:
            messagebox.showinfo("No profiles", f"No saved {kind} profiles were found.", parent=self.window); return
        name = self.profile_name_var.get().strip()
        if name not in profiles:
            name = sorted(profiles)[0]
            self.profile_name_var.set(name)
        data = profiles[name]
        try:
            if kind == "material":
                color = data.get("CUSTOM_COLOR", CUSTOM_COLOR)
                if not isinstance(color, (list, tuple)) or len(color) != 3 or not all(math.isfinite(float(c)) for c in color):
                    raise ValueError("Profile color must be three finite RGB values.")
                mode = data.get("MATERIAL_MODE", "Standard")
                if mode not in ("Standard", "Metallic", "Dielectric", "Glass", "Mirror"):
                    raise ValueError("Unknown material mode in profile.")
                globals()["COLOR_MODE"] = data.get("COLOR_MODE", "Palette")
                if COLOR_MODE not in COLOR_MODE_IDS:
                    raise ValueError("Unknown color style in profile.")
                palette_style = data.get("PALETTE_STYLE", PALETTE_STYLE)
                ghost_palette_style = data.get("GHOST_PALETTE_STYLE", GHOST_PALETTE_STYLE)
                threshold_mode = data.get("ESCAPE_THRESHOLD_MODE", ESCAPE_THRESHOLD_MODE)
                if palette_style not in PALETTE_STYLE_IDS or ghost_palette_style not in GHOST_PALETTE_STYLE_IDS:
                    raise ValueError("Unknown artistic palette in profile.")
                if threshold_mode not in ESCAPE_THRESHOLD_MODE_IDS:
                    raise ValueError("Unknown escape-threshold mode in profile.")
                globals()["PALETTE_STYLE"] = palette_style
                globals()["GHOST_PALETTE_STYLE"] = ghost_palette_style
                globals()["ESCAPE_THRESHOLD_MODE"] = threshold_mode
                globals()["CUSTOM_COLOR"] = tuple(max(0.0, min(1.0, float(c))) for c in color)
                globals()["ANTI_ALIASING"] = bool(data.get("ANTI_ALIASING", False))
                globals()["METALLIC_ENABLED"] = bool(data.get("METALLIC_ENABLED", False))
                globals()["METALLIC_REFLECTION_STRENGTH"] = max(0.0, min(3.0, float(data.get("METALLIC_REFLECTION_STRENGTH", 1.7))))
                globals()["METALLIC_GLOSSINESS"] = max(8.0, min(96.0, float(data.get("METALLIC_GLOSSINESS", 42.0))))
                globals()["MATERIAL_MODE"] = mode
                globals()["MATERIAL_ROUGHNESS"] = max(0.0, min(1.0, float(data.get("MATERIAL_ROUGHNESS", 0.18))))
                globals()["MATERIAL_IOR"] = max(1.0, min(2.6, float(data.get("MATERIAL_IOR", 1.46))))
                globals()["MATERIAL_TRANSMISSION"] = max(0.0, min(1.0, float(data.get("MATERIAL_TRANSMISSION", 0.78))))
                globals()["GLASS_PATH_STEPS"] = max(12, min(192, int(data.get("GLASS_PATH_STEPS", GLASS_PATH_STEPS))))
                globals()["GLASS_ITERATION_CAP"] = max(16, min(256, int(data.get("GLASS_ITERATION_CAP", GLASS_ITERATION_CAP))))
                globals()["MULTI_BOUNCE_ENABLED"] = bool(data.get("MULTI_BOUNCE_ENABLED", MULTI_BOUNCE_ENABLED))
                globals()["MAX_OPTICAL_BOUNCES"] = max(1, min(16, int(data.get("MAX_OPTICAL_BOUNCES", MAX_OPTICAL_BOUNCES))))
                globals()["SMOOTH_ESCAPE_COLORING"] = bool(data.get("SMOOTH_ESCAPE_COLORING", True))
                globals()["SMOOTH_COLOR_SCALE"] = max(0.05, min(20.0, float(data.get("SMOOTH_COLOR_SCALE", 1.2))))
                globals()["DETAIL_SCALE"] = max(0.1, min(256.0, float(data.get("DETAIL_SCALE", DETAIL_SCALE))))
            else:
                candidate = {key: globals()[key] for key in SETTING_NAMES}
                for key in SETTING_NAMES:
                    if key in data:
                        candidate[key] = parse_setting(key, str(data[key]))
                validate_settings(candidate)
                globals().update(candidate)
                object_mode = data.get("OBJECT_MODE", OBJECT_MODE)
                if object_mode not in OBJECT_MODE_IDS:
                    raise ValueError("Unknown test object mode in rendering profile.")
                projection_mode = data.get("PROJECTION_MODE", PROJECTION_MODE)
                if projection_mode not in PROJECTION_MODE_IDS:
                    raise ValueError("Unknown camera projection in rendering profile.")
                globals()["PROJECTION_MODE"] = projection_mode
                globals()["PROJECTION_MORPH"] = max(0.0, min(2.0, float(data.get("PROJECTION_MORPH", PROJECTION_MORPH))))
                globals()["OBJECT_MODE"] = object_mode
                graph_expression = str(data.get("COMPLEX_FUNCTION_EXPRESSION", COMPLEX_FUNCTION_EXPRESSION))
                globals()["COMPLEX_FUNCTION_EXPRESSION"] = graph_expression
                globals()["COMPLEX_GRAPH_GLSL_BODY"] = compile_complex_graph_expression(graph_expression)
                graph_coloring = data.get("COMPLEX_GRAPH_COLORING_MODE", COMPLEX_GRAPH_COLORING_MODE)
                if graph_coloring not in COMPLEX_GRAPH_COLORING_MODE_IDS:
                    raise ValueError("Unknown complex graph coloring mode in rendering profile.")
                globals()["COMPLEX_GRAPH_COLORING_MODE"] = graph_coloring
                axis_display = data.get("SCENE_AXIS_DISPLAY", SCENE_AXIS_DISPLAY)
                globals()["SCENE_AXIS_DISPLAY"] = axis_display if axis_display in SCENE_AXIS_DISPLAY_IDS else "Off"
                globals()["COMPLEX_GRAPH_INPUT_LINES"] = bool(data.get("COMPLEX_GRAPH_INPUT_LINES", COMPLEX_GRAPH_INPUT_LINES))
                globals()["COMPLEX_GRAPH_LINE_DETAIL"] = max(1.0, min(30.0, float(data.get("COMPLEX_GRAPH_LINE_DETAIL", COMPLEX_GRAPH_LINE_DETAIL))))
                globals()["GHOST_OVERLAY_ENABLED"] = bool(data.get("GHOST_OVERLAY_ENABLED", GHOST_OVERLAY_ENABLED))
                globals()["GHOST_OVERLAY_STRENGTH"] = max(0.0, min(1.0, float(data.get("GHOST_OVERLAY_STRENGTH", GHOST_OVERLAY_STRENGTH))))
                globals()["GHOST_OVERLAY_ANGLE"] = max(0.0, min(90.0, float(data.get("GHOST_OVERLAY_ANGLE", GHOST_OVERLAY_ANGLE))))
                globals()["GHOST_OVERLAY_RAY_COUNT"] = max(1, min(32, int(data.get("GHOST_OVERLAY_RAY_COUNT", GHOST_OVERLAY_RAY_COUNT))))
                globals()["SURFACE_GLOW"] = max(0.0, min(1.0, float(data.get("SURFACE_GLOW", SURFACE_GLOW))))
                fractal_type = data.get("FRACTAL_TYPE", FRACTAL_TYPE)
                if fractal_type not in FRACTAL_TYPE_IDS:
                    raise ValueError("Unknown fractal equation in rendering profile.")
                globals()["FRACTAL_TYPE"] = fractal_type
                for key in ("QUATERNION_Z0", "QUATERNION_C"):
                    raw_vector = data.get(key, globals()[key])
                    if not isinstance(raw_vector, (list, tuple)) or len(raw_vector) != 4:
                        raise ValueError(f"{key} must contain four coordinates in a rendering profile.")
                    vector = tuple(float(v) for v in raw_vector)
                    if not all(math.isfinite(v) for v in vector):
                        raise ValueError(f"{key} contains a non-finite coordinate in a rendering profile.")
                    globals()[key] = tuple(max(-2.0, min(2.0, v)) for v in vector)
                globals()["GEOMETRY_RADIUS"] = max(0.15, min(1.4, float(data.get("GEOMETRY_RADIUS", GEOMETRY_RADIUS))))
                globals()["GEOMETRY_RADIUS_2"] = max(0.15, min(1.4, float(data.get("GEOMETRY_RADIUS_2", GEOMETRY_RADIUS_2))))
                globals()["GEOMETRY_THICKNESS"] = max(0.02, min(0.50, float(data.get("GEOMETRY_THICKNESS", GEOMETRY_THICKNESS))))
                globals()["MENGER_ITERATIONS"] = max(1, min(7, int(data.get("MENGER_ITERATIONS", MENGER_ITERATIONS))))
                globals()["SCENE_OBJECTS"] = sanitize_scene_objects(data.get("SCENE_OBJECTS", SCENE_OBJECTS))
                globals()["MULTI_BOUNCE_ENABLED"] = bool(data.get("MULTI_BOUNCE_ENABLED", MULTI_BOUNCE_ENABLED))
                globals()["MAX_OPTICAL_BOUNCES"] = max(1, min(16, int(data.get("MAX_OPTICAL_BOUNCES", MAX_OPTICAL_BOUNCES))))
                geometry_values = clamp_geometry_parameters(OBJECT_MODE, GEOMETRY_RADIUS, GEOMETRY_RADIUS_2, GEOMETRY_THICKNESS)
                globals().update(dict(zip(("GEOMETRY_RADIUS", "GEOMETRY_RADIUS_2", "GEOMETRY_THICKNESS"), geometry_values)))
                globals()["SMOOTH_COLOR_SCALE"] = max(0.05, min(20.0, float(data.get("SMOOTH_COLOR_SCALE", SMOOTH_COLOR_SCALE))))
                globals()["DISTANCE_ESTIMATION_ENABLED"] = bool(data.get("DISTANCE_ESTIMATION_ENABLED", DISTANCE_ESTIMATION_ENABLED))
                globals()["DISTANCE_ESTIMATION_HIT_THRESHOLD"] = max(0.0001, min(0.05, float(data.get("DISTANCE_ESTIMATION_HIT_THRESHOLD", DISTANCE_ESTIMATION_HIT_THRESHOLD))))
                FIXED_UNIFORMS.update(build_fixed_uniforms())
            # Version-tolerant appearance sidecars: older profiles simply inherit current/default values.
            preview_mode = data.get("PREVIEW_TRAVERSAL_MODE", PREVIEW_TRAVERSAL_MODE)
            globals()["PREVIEW_TRAVERSAL_MODE"] = preview_mode if preview_mode in PREVIEW_TRAVERSAL_MODES else PREVIEW_TRAVERSAL_MODES[0]
            globals()["FLOOR_ENABLED"] = bool(data.get("FLOOR_ENABLED", FLOOR_ENABLED))
            globals()["FLOOR_HEIGHT"] = max(-5.0, min(2.0, float(data.get("FLOOR_HEIGHT", FLOOR_HEIGHT))))
            floor_color = data.get("FLOOR_COLOR", FLOOR_COLOR)
            if isinstance(floor_color, (list, tuple)) and len(floor_color) == 3:
                globals()["FLOOR_COLOR"] = tuple(max(0.0, min(1.0, float(c))) for c in floor_color)
            floor_mode = data.get("FLOOR_MATERIAL_MODE", FLOOR_MATERIAL_MODE)
            globals()["FLOOR_MATERIAL_MODE"] = floor_mode if floor_mode in FLOOR_MATERIAL_MODE_IDS else "Standard"
            globals()["FLOOR_ROUGHNESS"] = max(0.0, min(1.0, float(data.get("FLOOR_ROUGHNESS", FLOOR_ROUGHNESS))))
            globals()["FLOOR_REFLECTION_STRENGTH"] = max(0.0, min(3.0, float(data.get("FLOOR_REFLECTION_STRENGTH", FLOOR_REFLECTION_STRENGTH))))
            globals()["FLOOR_SHADOWS_ENABLED"] = bool(data.get("FLOOR_SHADOWS_ENABLED", FLOOR_SHADOWS_ENABLED))
            if "SCENE_OBJECTS" in data:
                globals()["SCENE_OBJECTS"] = sanitize_scene_objects(data["SCENE_OBJECTS"])
            if kind == "render":
                self._restore_camera_lens_settings(data)
            FIXED_UNIFORMS.update(build_fixed_uniforms())
            self._sync_controls_from_globals()
            self.settings_changed = True
            self.status.set(f'Loaded {kind} profile "{name}".')
        except (ValueError, TypeError, KeyError, OverflowError) as error:
            messagebox.showerror("Could not load profile", str(error), parent=self.window)

    def _read_export_presets(self):
        try:
            payload = json.loads(EXPORT_PRESET_FILE.read_text(encoding="utf-8"))
            return payload.get("presets", {}) if isinstance(payload, dict) else {}
        except (OSError, json.JSONDecodeError):
            return {}

    def _write_export_presets(self, presets):
        EXPORT_PRESET_FILE.parent.mkdir(parents=True, exist_ok=True)
        tmp = EXPORT_PRESET_FILE.with_suffix(EXPORT_PRESET_FILE.suffix + ".tmp")
        tmp.write_text(json.dumps({"version": 1, "presets": presets}, indent=2), encoding="utf-8")
        tmp.replace(EXPORT_PRESET_FILE)

    def _refresh_export_presets(self):
        presets = self._read_export_presets()
        if hasattr(self, "export_profile_combo"):
            values = sorted(presets)
            self.export_profile_combo.configure(values=values)
            if self.export_profile_var.get() not in values and values:
                self.export_profile_var.set(values[0])

    def save_export_preset(self):
        name = self.export_profile_name_var.get().strip()
        if not name:
            messagebox.showwarning("Preset name required", "Enter a preset name.", parent=self.window)
            return
        presets = self._read_export_presets()
        payload = {key: globals()[key] for key in SETTING_NAMES}
        payload.update({
            **camera_lens_settings_snapshot(),
            "ANTI_ALIASING": ANTI_ALIASING,
            "PROJECTION_MODE": PROJECTION_MODE,
            "PROJECTION_MORPH": PROJECTION_MORPH,
            "COLOR_MODE": COLOR_MODE,
            "CUSTOM_COLOR": list(CUSTOM_COLOR),
            "ESCAPE_THRESHOLD_MODE": ESCAPE_THRESHOLD_MODE,
            "FRACTAL_TYPE": FRACTAL_TYPE,
            "COMPLEX_FUNCTION_EXPRESSION": COMPLEX_FUNCTION_EXPRESSION,
            "COMPLEX_GRAPH_COLORING_MODE": COMPLEX_GRAPH_COLORING_MODE,
            "QUATERNION_Z0": list(QUATERNION_Z0), "QUATERNION_C": list(QUATERNION_C),
            "PALETTE_STYLE": PALETTE_STYLE, "GHOST_PALETTE_STYLE": GHOST_PALETTE_STYLE,
            "WORLD_UP_LOCK": WORLD_UP_LOCK,
            "USER_SPHERE_ENABLED": USER_SPHERE_ENABLED, "USER_SPHERE_COLOR": list(USER_SPHERE_COLOR),
            "USER_SPHERE_RADIUS": USER_SPHERE_RADIUS, "USER_SPHERE_DISTANCE": USER_SPHERE_DISTANCE,
            "DIVIDER_ENABLED": DIVIDER_ENABLED, "DIVIDER_POINT": list(DIVIDER_POINT),
            "DIVIDER_NORMAL": list(DIVIDER_NORMAL), "DIVIDER_KEEP_POSITIVE": DIVIDER_KEEP_POSITIVE,
            "METALLIC_ENABLED": METALLIC_ENABLED,
            "METALLIC_REFLECTION_STRENGTH": METALLIC_REFLECTION_STRENGTH,
            "METALLIC_GLOSSINESS": METALLIC_GLOSSINESS,
            "MATERIAL_MODE": MATERIAL_MODE,
            "MATERIAL_ROUGHNESS": MATERIAL_ROUGHNESS,
            "MATERIAL_IOR": MATERIAL_IOR,
            "MATERIAL_TRANSMISSION": MATERIAL_TRANSMISSION,
            "GLASS_PATH_STEPS": GLASS_PATH_STEPS,
            "GLASS_ITERATION_CAP": GLASS_ITERATION_CAP,
            "MULTI_BOUNCE_ENABLED": MULTI_BOUNCE_ENABLED,
            "MAX_OPTICAL_BOUNCES": MAX_OPTICAL_BOUNCES,
            "SMOOTH_ESCAPE_COLORING": SMOOTH_ESCAPE_COLORING,
            "DISTANCE_ESTIMATION_ENABLED": DISTANCE_ESTIMATION_ENABLED,
            "DISTANCE_ESTIMATION_HIT_THRESHOLD": DISTANCE_ESTIMATION_HIT_THRESHOLD,
            "SMOOTH_COLOR_SCALE": SMOOTH_COLOR_SCALE,
            "ESCAPE_RADIUS_SQUARED": ESCAPE_RADIUS_SQUARED,
            "PARAMETER_OFFSET_X": PARAMETER_OFFSET_X,
            "PARAMETER_OFFSET_Y": PARAMETER_OFFSET_Y,
            "OBJECT_MODE": OBJECT_MODE,
            "GEOMETRY_RADIUS": GEOMETRY_RADIUS,
            "GEOMETRY_RADIUS_2": GEOMETRY_RADIUS_2,
            "GEOMETRY_THICKNESS": GEOMETRY_THICKNESS,
            "MENGER_ITERATIONS": MENGER_ITERATIONS,
            "SCENE_OBJECTS": deepcopy(SCENE_OBJECTS),
            "PREVIEW_TRAVERSAL_MODE": PREVIEW_TRAVERSAL_MODE,
            "FLOOR_ENABLED": FLOOR_ENABLED, "FLOOR_HEIGHT": FLOOR_HEIGHT,
            "FLOOR_COLOR": list(FLOOR_COLOR), "FLOOR_MATERIAL_MODE": FLOOR_MATERIAL_MODE,
            "FLOOR_ROUGHNESS": FLOOR_ROUGHNESS, "FLOOR_REFLECTION_STRENGTH": FLOOR_REFLECTION_STRENGTH,
            "FLOOR_SHADOWS_ENABLED": FLOOR_SHADOWS_ENABLED,
        })
        presets[name] = payload
        try:
            self._write_export_presets(presets)
        except OSError as error:
            messagebox.showerror("Could not save export preset", str(error), parent=self.window)
            return
        self.export_profile_var.set(name)
        self._refresh_export_presets()
        self.status.set(f'Saved reproducible export preset "{name}".')

    def load_export_preset(self):
        name = self.export_profile_var.get()
        data = self._read_export_presets().get(name)
        if not isinstance(data, dict):
            messagebox.showinfo("No preset selected", "Select a saved export preset first.", parent=self.window)
            return
        try:
            candidate = {key: globals()[key] for key in SETTING_NAMES}
            for key in SETTING_NAMES:
                if key in data:
                    candidate[key] = parse_setting(key, str(data[key]))
            validate_settings(candidate)
            color = data.get("CUSTOM_COLOR", CUSTOM_COLOR)
            if not isinstance(color, (list, tuple)) or len(color) != 3:
                raise ValueError("Export preset color must have three channels.")
            color = tuple(float(c) for c in color)
            if not all(math.isfinite(c) for c in color):
                raise ValueError("Export preset color contains a non-finite value.")
            color = tuple(max(0.0, min(1.0, c)) for c in color)
            color_mode = data.get("COLOR_MODE", COLOR_MODE)
            threshold_mode = data.get("ESCAPE_THRESHOLD_MODE", ESCAPE_THRESHOLD_MODE)
            palette_style = data.get("PALETTE_STYLE", PALETTE_STYLE)
            ghost_palette_style = data.get("GHOST_PALETTE_STYLE", GHOST_PALETTE_STYLE)
            material_mode = data.get("MATERIAL_MODE", MATERIAL_MODE)
            if color_mode not in COLOR_MODE_IDS:
                raise ValueError("Export preset contains an unknown color mode.")
            if threshold_mode not in ESCAPE_THRESHOLD_MODE_IDS:
                raise ValueError("Export preset contains an unknown escape-threshold mode.")
            if palette_style not in PALETTE_STYLE_IDS or ghost_palette_style not in GHOST_PALETTE_STYLE_IDS:
                raise ValueError("Export preset contains an unknown artistic palette.")
            if material_mode not in ("Standard", "Metallic", "Dielectric", "Glass", "Mirror"):
                raise ValueError("Export preset contains an unknown material mode.")
            projection_mode = data.get("PROJECTION_MODE", PROJECTION_MODE)
            if projection_mode not in PROJECTION_MODE_IDS:
                raise ValueError("Export preset contains an unknown camera projection.")

            globals().update(candidate)
            globals()["PROJECTION_MODE"] = projection_mode
            globals()["PROJECTION_MORPH"] = max(0.0, min(2.0, float(data.get("PROJECTION_MORPH", PROJECTION_MORPH))))
            object_mode = data.get("OBJECT_MODE", OBJECT_MODE)
            if object_mode not in OBJECT_MODE_IDS:
                raise ValueError("Export preset contains an unknown test object mode.")
            globals()["OBJECT_MODE"] = object_mode
            graph_expression = str(data.get("COMPLEX_FUNCTION_EXPRESSION", COMPLEX_FUNCTION_EXPRESSION))
            globals()["COMPLEX_FUNCTION_EXPRESSION"] = graph_expression
            globals()["COMPLEX_GRAPH_GLSL_BODY"] = compile_complex_graph_expression(graph_expression)
            graph_coloring = data.get("COMPLEX_GRAPH_COLORING_MODE", COMPLEX_GRAPH_COLORING_MODE)
            if graph_coloring not in COMPLEX_GRAPH_COLORING_MODE_IDS:
                raise ValueError("Export preset contains an unknown complex graph coloring mode.")
            globals()["COMPLEX_GRAPH_COLORING_MODE"] = graph_coloring
            axis_display = data.get("SCENE_AXIS_DISPLAY", SCENE_AXIS_DISPLAY)
            globals()["SCENE_AXIS_DISPLAY"] = axis_display if axis_display in SCENE_AXIS_DISPLAY_IDS else "Off"
            globals()["COMPLEX_GRAPH_INPUT_LINES"] = bool(data.get("COMPLEX_GRAPH_INPUT_LINES", COMPLEX_GRAPH_INPUT_LINES))
            globals()["COMPLEX_GRAPH_LINE_DETAIL"] = max(1.0, min(30.0, float(data.get("COMPLEX_GRAPH_LINE_DETAIL", COMPLEX_GRAPH_LINE_DETAIL))))
            globals()["GHOST_OVERLAY_ENABLED"] = bool(data.get("GHOST_OVERLAY_ENABLED", GHOST_OVERLAY_ENABLED))
            globals()["GHOST_OVERLAY_STRENGTH"] = max(0.05, min(0.8, float(data.get("GHOST_OVERLAY_STRENGTH", GHOST_OVERLAY_STRENGTH))))
            globals()["GHOST_OVERLAY_ANGLE"] = max(1.0, min(80.0, float(data.get("GHOST_OVERLAY_ANGLE", GHOST_OVERLAY_ANGLE))))
            globals()["GHOST_OVERLAY_RAY_COUNT"] = max(1, min(8, int(data.get("GHOST_OVERLAY_RAY_COUNT", GHOST_OVERLAY_RAY_COUNT))))
            globals()["SURFACE_GLOW"] = max(0.0, min(0.8, float(data.get("SURFACE_GLOW", SURFACE_GLOW))))
            fractal_type = data.get("FRACTAL_TYPE", FRACTAL_TYPE)
            if fractal_type not in FRACTAL_TYPE_IDS:
                raise ValueError("Export preset contains an unknown fractal equation.")
            globals()["FRACTAL_TYPE"] = fractal_type
            for key in ("QUATERNION_Z0", "QUATERNION_C"):
                raw_vector = data.get(key, globals()[key])
                if not isinstance(raw_vector, (list, tuple)) or len(raw_vector) != 4:
                    raise ValueError(f"{key} must contain four coordinates in an export preset.")
                vector = tuple(float(v) for v in raw_vector)
                if not all(math.isfinite(v) for v in vector):
                    raise ValueError(f"{key} contains a non-finite coordinate in an export preset.")
                globals()[key] = tuple(max(-2.0, min(2.0, v)) for v in vector)
            globals()["GEOMETRY_RADIUS"] = max(0.15, min(1.4, float(data.get("GEOMETRY_RADIUS", GEOMETRY_RADIUS))))
            globals()["GEOMETRY_RADIUS_2"] = max(0.15, min(1.4, float(data.get("GEOMETRY_RADIUS_2", GEOMETRY_RADIUS_2))))
            globals()["GEOMETRY_THICKNESS"] = max(0.02, min(0.50, float(data.get("GEOMETRY_THICKNESS", GEOMETRY_THICKNESS))))
            globals()["MENGER_ITERATIONS"] = max(1, min(7, int(data.get("MENGER_ITERATIONS", MENGER_ITERATIONS))))
            globals()["SCENE_OBJECTS"] = sanitize_scene_objects(data.get("SCENE_OBJECTS", SCENE_OBJECTS))
            geometry_values = clamp_geometry_parameters(OBJECT_MODE, GEOMETRY_RADIUS, GEOMETRY_RADIUS_2, GEOMETRY_THICKNESS)
            globals().update(dict(zip(("GEOMETRY_RADIUS", "GEOMETRY_RADIUS_2", "GEOMETRY_THICKNESS"), geometry_values)))
            globals()["CUSTOM_COLOR"] = color
            globals()["COLOR_MODE"] = color_mode
            globals()["ESCAPE_THRESHOLD_MODE"] = threshold_mode
            globals()["PALETTE_STYLE"] = palette_style
            globals()["GHOST_PALETTE_STYLE"] = ghost_palette_style
            globals()["WORLD_UP_LOCK"] = bool(data.get("WORLD_UP_LOCK", WORLD_UP_LOCK))
            globals()["USER_SPHERE_ENABLED"] = bool(data.get("USER_SPHERE_ENABLED", USER_SPHERE_ENABLED))
            sphere_color = data.get("USER_SPHERE_COLOR", USER_SPHERE_COLOR)
            if isinstance(sphere_color, (list, tuple)) and len(sphere_color) == 3 and all(math.isfinite(float(v)) for v in sphere_color):
                globals()["USER_SPHERE_COLOR"] = tuple(max(0.0, min(1.0, float(v))) for v in sphere_color)
            globals()["USER_SPHERE_RADIUS"] = max(0.01, min(0.18, float(data.get("USER_SPHERE_RADIUS", USER_SPHERE_RADIUS))))
            globals()["USER_SPHERE_DISTANCE"] = max(0.02, min(0.35, float(data.get("USER_SPHERE_DISTANCE", USER_SPHERE_DISTANCE))))
            globals()["DIVIDER_ENABLED"] = bool(data.get("DIVIDER_ENABLED", DIVIDER_ENABLED))
            divider_point = data.get("DIVIDER_POINT", DIVIDER_POINT)
            divider_normal = data.get("DIVIDER_NORMAL", DIVIDER_NORMAL)
            if isinstance(divider_point, (list, tuple)) and len(divider_point) == 4 and all(math.isfinite(float(v)) for v in divider_point):
                globals()["DIVIDER_POINT"] = tuple(max(-3.0, min(3.0, float(v))) for v in divider_point)
            if isinstance(divider_normal, (list, tuple)) and len(divider_normal) == 4 and all(math.isfinite(float(v)) for v in divider_normal):
                normal = np.asarray(divider_normal, dtype=np.float64)
                norm = float(np.linalg.norm(normal))
                globals()["DIVIDER_NORMAL"] = tuple(normal / norm) if norm > 1e-8 else (0.0, 1.0, 0.0, 0.0)
            globals()["DIVIDER_KEEP_POSITIVE"] = bool(data.get("DIVIDER_KEEP_POSITIVE", DIVIDER_KEEP_POSITIVE))
            globals()["ANTI_ALIASING"] = bool(data.get("ANTI_ALIASING", ANTI_ALIASING))
            globals()["METALLIC_ENABLED"] = bool(data.get("METALLIC_ENABLED", METALLIC_ENABLED))
            globals()["METALLIC_REFLECTION_STRENGTH"] = max(0.0, min(3.0, float(data.get("METALLIC_REFLECTION_STRENGTH", METALLIC_REFLECTION_STRENGTH))))
            globals()["METALLIC_GLOSSINESS"] = max(8.0, min(96.0, float(data.get("METALLIC_GLOSSINESS", METALLIC_GLOSSINESS))))
            globals()["MATERIAL_MODE"] = material_mode
            globals()["MATERIAL_ROUGHNESS"] = max(0.0, min(1.0, float(data.get("MATERIAL_ROUGHNESS", MATERIAL_ROUGHNESS))))
            globals()["MATERIAL_IOR"] = max(1.0, min(2.6, float(data.get("MATERIAL_IOR", MATERIAL_IOR))))
            globals()["MATERIAL_TRANSMISSION"] = max(0.0, min(1.0, float(data.get("MATERIAL_TRANSMISSION", MATERIAL_TRANSMISSION))))
            globals()["GLASS_PATH_STEPS"] = max(12, min(192, int(data.get("GLASS_PATH_STEPS", GLASS_PATH_STEPS))))
            globals()["GLASS_ITERATION_CAP"] = max(16, min(256, int(data.get("GLASS_ITERATION_CAP", GLASS_ITERATION_CAP))))
            globals()["MULTI_BOUNCE_ENABLED"] = bool(data.get("MULTI_BOUNCE_ENABLED", MULTI_BOUNCE_ENABLED))
            globals()["MAX_OPTICAL_BOUNCES"] = max(1, min(16, int(data.get("MAX_OPTICAL_BOUNCES", MAX_OPTICAL_BOUNCES))))
            globals()["SMOOTH_ESCAPE_COLORING"] = bool(data.get("SMOOTH_ESCAPE_COLORING", SMOOTH_ESCAPE_COLORING))
            globals()["DISTANCE_ESTIMATION_ENABLED"] = bool(data.get("DISTANCE_ESTIMATION_ENABLED", DISTANCE_ESTIMATION_ENABLED))
            globals()["DISTANCE_ESTIMATION_HIT_THRESHOLD"] = max(0.0001, min(0.05, float(data.get("DISTANCE_ESTIMATION_HIT_THRESHOLD", DISTANCE_ESTIMATION_HIT_THRESHOLD))))
            globals()["SMOOTH_COLOR_SCALE"] = max(0.05, min(20.0, float(data.get("SMOOTH_COLOR_SCALE", SMOOTH_COLOR_SCALE))))
            preview_mode = data.get("PREVIEW_TRAVERSAL_MODE", PREVIEW_TRAVERSAL_MODE)
            globals()["PREVIEW_TRAVERSAL_MODE"] = preview_mode if preview_mode in PREVIEW_TRAVERSAL_MODES else PREVIEW_TRAVERSAL_MODES[0]
            globals()["FLOOR_ENABLED"] = bool(data.get("FLOOR_ENABLED", FLOOR_ENABLED))
            globals()["FLOOR_HEIGHT"] = max(-5.0, min(2.0, float(data.get("FLOOR_HEIGHT", FLOOR_HEIGHT))))
            floor_color = data.get("FLOOR_COLOR", FLOOR_COLOR)
            if isinstance(floor_color, (list, tuple)) and len(floor_color) == 3:
                globals()["FLOOR_COLOR"] = tuple(max(0.0, min(1.0, float(c))) for c in floor_color)
            floor_mode = data.get("FLOOR_MATERIAL_MODE", FLOOR_MATERIAL_MODE)
            globals()["FLOOR_MATERIAL_MODE"] = floor_mode if floor_mode in FLOOR_MATERIAL_MODE_IDS else "Standard"
            globals()["FLOOR_ROUGHNESS"] = max(0.0, min(1.0, float(data.get("FLOOR_ROUGHNESS", FLOOR_ROUGHNESS))))
            globals()["FLOOR_REFLECTION_STRENGTH"] = max(0.0, min(3.0, float(data.get("FLOOR_REFLECTION_STRENGTH", FLOOR_REFLECTION_STRENGTH))))
            globals()["FLOOR_SHADOWS_ENABLED"] = bool(data.get("FLOOR_SHADOWS_ENABLED", FLOOR_SHADOWS_ENABLED))
            palette_style = data.get("PALETTE_STYLE", PALETTE_STYLE)
            ghost_palette_style = data.get("GHOST_PALETTE_STYLE", GHOST_PALETTE_STYLE)
            threshold_mode = data.get("ESCAPE_THRESHOLD_MODE", ESCAPE_THRESHOLD_MODE)
            if palette_style not in PALETTE_STYLE_IDS or ghost_palette_style not in GHOST_PALETTE_STYLE_IDS:
                raise ValueError("Profile contains an unknown artistic palette.")
            if threshold_mode not in ESCAPE_THRESHOLD_MODE_IDS:
                raise ValueError("Profile contains an unknown escape-threshold mode.")
            globals()["PALETTE_STYLE"] = palette_style
            globals()["GHOST_PALETTE_STYLE"] = ghost_palette_style
            globals()["ESCAPE_THRESHOLD_MODE"] = threshold_mode
            globals()["WORLD_UP_LOCK"] = bool(data.get("WORLD_UP_LOCK", WORLD_UP_LOCK))
            globals()["USER_SPHERE_ENABLED"] = bool(data.get("USER_SPHERE_ENABLED", USER_SPHERE_ENABLED))
            sphere_color = data.get("USER_SPHERE_COLOR", USER_SPHERE_COLOR)
            if isinstance(sphere_color, (list, tuple)) and len(sphere_color) == 3 and all(math.isfinite(float(v)) for v in sphere_color):
                globals()["USER_SPHERE_COLOR"] = tuple(max(0.0, min(1.0, float(v))) for v in sphere_color)
            globals()["USER_SPHERE_RADIUS"] = max(0.01, min(0.18, float(data.get("USER_SPHERE_RADIUS", USER_SPHERE_RADIUS))))
            globals()["USER_SPHERE_DISTANCE"] = max(0.02, min(0.35, float(data.get("USER_SPHERE_DISTANCE", USER_SPHERE_DISTANCE))))
            globals()["DIVIDER_ENABLED"] = bool(data.get("DIVIDER_ENABLED", DIVIDER_ENABLED))
            divider_point = data.get("DIVIDER_POINT", DIVIDER_POINT)
            divider_normal = data.get("DIVIDER_NORMAL", DIVIDER_NORMAL)
            if isinstance(divider_point, (list, tuple)) and len(divider_point) == 4 and all(math.isfinite(float(v)) for v in divider_point):
                globals()["DIVIDER_POINT"] = tuple(max(-3.0, min(3.0, float(v))) for v in divider_point)
            if isinstance(divider_normal, (list, tuple)) and len(divider_normal) == 4 and all(math.isfinite(float(v)) for v in divider_normal):
                normal = np.asarray(divider_normal, dtype=np.float64)
                norm = float(np.linalg.norm(normal))
                globals()["DIVIDER_NORMAL"] = tuple(normal / norm) if norm > 1e-8 else (0.0, 1.0, 0.0, 0.0)
            globals()["DIVIDER_KEEP_POSITIVE"] = bool(data.get("DIVIDER_KEEP_POSITIVE", DIVIDER_KEEP_POSITIVE))
            self._restore_camera_lens_settings(data)
            FIXED_UNIFORMS.update(build_fixed_uniforms())
            self._sync_controls_from_globals()
            self.settings_changed = True
            self.status.set(f'Loaded export preset "{name}".')
        except (ValueError, TypeError, KeyError, OverflowError) as error:
            messagebox.showerror("Could not load export preset", str(error), parent=self.window)

    def cancel_export(self):
        if not self.export_in_progress:
            self.status.set("No export is running.")
            return
        self.export_cancel_requested = True
        self.status.set("Export cancellation requested; it will stop after the current tile.")

    def request_benchmark(self):
        self.benchmark_requested = True
        self.status.set("Shading benchmark queued; it will run in the render loop.")

    # ----- Persistent viewpoint bookmarks --------------------------------

    def _read_bookmarks(self) -> list[dict]:
        if not BOOKMARK_FILE.exists():
            return []
        try:
            with BOOKMARK_FILE.open("r", encoding="utf-8") as file:
                payload = json.load(file)
        except (OSError, json.JSONDecodeError) as error:
            self.status.set(f"Could not read bookmarks: {error}")
            return []
        if not isinstance(payload, dict) or not isinstance(payload.get("bookmarks"), list):
            self.status.set("Bookmark file has an unexpected format; starting with an empty list.")
            return []
        return [item for item in payload["bookmarks"] if isinstance(item, dict) and isinstance(item.get("name"), str)]

    def _write_bookmarks(self):
        BOOKMARK_FILE.parent.mkdir(parents=True, exist_ok=True)
        temporary = BOOKMARK_FILE.with_suffix(BOOKMARK_FILE.suffix + ".tmp")
        with temporary.open("w", encoding="utf-8") as file:
            json.dump({"version": 1, "bookmarks": self._bookmarks}, file, indent=2, ensure_ascii=False)
            file.write("\n")
        temporary.replace(BOOKMARK_FILE)

    def _refresh_bookmark_list(self, preferred_name=None):
        previous = preferred_name or self.bookmark_var.get()
        self._bookmarks = self._read_bookmarks()
        names = [item["name"] for item in self._bookmarks]
        if hasattr(self, "bookmark_combo"):
            self.bookmark_combo.configure(values=names)
        selected = previous if previous in names else (names[0] if names else "")
        self.bookmark_var.set(selected)
        selected_item = next((item for item in self._bookmarks if item.get("name") == selected), None)
        if hasattr(self, "bookmark_notes_var"):
            self.bookmark_notes_var.set(str(selected_item.get("notes", "")) if selected_item else "")

    def save_current_bookmark(self):
        name = self.bookmark_name_var.get().strip()
        if not name:
            messagebox.showwarning("Bookmark name required", "Enter a name for this viewpoint.", parent=self.window)
            return
        if self.get_current_state is None:
            messagebox.showerror("Cannot save bookmark", "Runtime state is unavailable.", parent=self.window)
            return
        existing_index = next((i for i, item in enumerate(self._bookmarks) if item.get("name", "").casefold() == name.casefold()), None)
        if existing_index is not None and not messagebox.askyesno(
            "Replace bookmark?", f'A bookmark named "{name}" already exists. Replace it?', parent=self.window
        ):
            return
        bookmark = self.get_current_state()
        bookmark["name"] = name
        bookmark["notes"] = self.bookmark_notes_var.get().strip()
        bookmark["saved_at"] = datetime.now().isoformat(timespec="seconds")
        if existing_index is None:
            self._bookmarks.append(bookmark)
        else:
            self._bookmarks[existing_index] = bookmark
        try:
            self._write_bookmarks()
        except OSError as error:
            messagebox.showerror("Could not save bookmark", str(error), parent=self.window)
            return
        self.bookmark_name_var.set(name)
        self._refresh_bookmark_list(name)
        self.status.set(f'Saved viewpoint "{name}" to {BOOKMARK_FILE}.')

    def _on_bookmark_selected(self, _event=None):
        bookmark = self._selected_bookmark()
        self.bookmark_notes_var.set(str(bookmark.get("notes", "")) if bookmark else "")

    def _selected_bookmark(self):
        name = self.bookmark_var.get()
        return next((item for item in self._bookmarks if item.get("name") == name), None)

    def _apply_bookmark_settings(self, bookmark: dict):
        global COMPLEX_FUNCTION_EXPRESSION, COMPLEX_GRAPH_GLSL_BODY, COMPLEX_GRAPH_COLORING_MODE
        global COLOR_MODE, CUSTOM_COLOR, ANTI_ALIASING, METALLIC_ENABLED
        global OBJECT_MODE, GEOMETRY_RADIUS, GEOMETRY_RADIUS_2, GEOMETRY_THICKNESS, MENGER_ITERATIONS, SCENE_OBJECTS
        global METALLIC_REFLECTION_STRENGTH, METALLIC_GLOSSINESS
        global MATERIAL_MODE, MATERIAL_ROUGHNESS, MATERIAL_IOR, MATERIAL_TRANSMISSION
        global GLASS_PATH_STEPS, GLASS_ITERATION_CAP, MULTI_BOUNCE_ENABLED, MAX_OPTICAL_BOUNCES
        global SMOOTH_ESCAPE_COLORING, SMOOTH_COLOR_SCALE, DISTANCE_ESTIMATION_ENABLED, DISTANCE_ESTIMATION_HIT_THRESHOLD
        global PROJECTION_MODE, PROJECTION_MORPH, PREVIEW_TRAVERSAL_MODE
        global FLOOR_ENABLED, FLOOR_HEIGHT, FLOOR_COLOR, FLOOR_MATERIAL_MODE, FLOOR_ROUGHNESS, FLOOR_REFLECTION_STRENGTH, FLOOR_SHADOWS_ENABLED
        global ESCAPE_THRESHOLD_MODE, PALETTE_STYLE, PALETTE_POINT, GHOST_PALETTE_STYLE, WORLD_UP_LOCK
        global USER_SPHERE_ENABLED, USER_SPHERE_COLOR, USER_SPHERE_RADIUS, USER_SPHERE_DISTANCE
        global DIVIDER_ENABLED, DIVIDER_POINT, DIVIDER_NORMAL, DIVIDER_KEEP_POSITIVE
        global SCREENSHOT_RELATIVE_RESOLUTION_ENABLED, GHOST_OVERLAY_ENABLED
        global SCENE_AXIS_DISPLAY, COMPLEX_GRAPH_INPUT_LINES, COMPLEX_GRAPH_LINE_DETAIL
        settings = bookmark.get("settings", {})
        if not isinstance(settings, dict):
            raise ValueError("This bookmark does not contain valid settings.")

        numeric_names = set(BOOKMARK_SETTING_NAMES) - {
            "COLOR_MODE", "CUSTOM_COLOR", "ANTI_ALIASING", "METALLIC_ENABLED",
            "CAMERA_DOF_ENABLED", "CAMERA_AUTOFOCUS_ENABLED", "CAMERA_FOCUS_POINT", "CAMERA_TONE_MAPPING",
            "FRACTAL_TYPE", "QUATERNION_Z0", "QUATERNION_C",
            "MATERIAL_MODE", "PROJECTION_MODE", "SMOOTH_ESCAPE_COLORING", "DISTANCE_ESTIMATION_ENABLED", "MULTI_BOUNCE_ENABLED", "OBJECT_MODE", "SCENE_OBJECTS",
            "PREVIEW_TRAVERSAL_MODE", "FLOOR_ENABLED", "FLOOR_COLOR", "FLOOR_MATERIAL_MODE", "FLOOR_SHADOWS_ENABLED",
            "ESCAPE_THRESHOLD_MODE", "PALETTE_STYLE", "GHOST_PALETTE_STYLE", "WORLD_UP_LOCK",
            "USER_SPHERE_ENABLED", "USER_SPHERE_COLOR", "USER_SPHERE_RADIUS", "USER_SPHERE_DISTANCE",
            "DIVIDER_ENABLED", "DIVIDER_POINT", "DIVIDER_NORMAL", "DIVIDER_KEEP_POSITIVE",
            "SCREENSHOT_RELATIVE_RESOLUTION_ENABLED", "COMPLEX_FUNCTION_EXPRESSION", "COMPLEX_GRAPH_COLORING_MODE",
            "SCENE_AXIS_DISPLAY", "COMPLEX_GRAPH_INPUT_LINES", "COMPLEX_GRAPH_LINE_DETAIL",
            "GHOST_OVERLAY_ENABLED",
        }
        updates = {}
        for name in numeric_names:
            if name in settings:
                # Preserve integer types (iteration counts, step counts, dimensions)
                # so these values remain valid in the settings entries on later runs.
                updates[name] = parse_setting(name, str(settings[name]))
        if "COLOR_MODE" in settings and settings["COLOR_MODE"] not in COLOR_MODE_IDS:
            raise ValueError("Bookmark contains an unknown color mode.")
        if settings.get("ESCAPE_THRESHOLD_MODE", ESCAPE_THRESHOLD_MODE) not in ESCAPE_THRESHOLD_MODE_IDS:
            raise ValueError("Bookmark contains an unknown escape-threshold mode.")
        if settings.get("PALETTE_STYLE", PALETTE_STYLE) not in PALETTE_STYLE_IDS:
            raise ValueError("Bookmark contains an unknown artistic palette.")
        if settings.get("GHOST_PALETTE_STYLE", GHOST_PALETTE_STYLE) not in GHOST_PALETTE_STYLE_IDS:
            raise ValueError("Bookmark contains an unknown ghost palette.")
        if settings.get("MATERIAL_MODE", MATERIAL_MODE) not in ("Standard", "Metallic", "Dielectric", "Glass", "Mirror"):
            raise ValueError("Bookmark contains an unknown material mode.")
        if settings.get("PROJECTION_MODE", PROJECTION_MODE) not in PROJECTION_MODE_IDS:
            raise ValueError("Bookmark contains an unknown camera projection.")
        if settings.get("OBJECT_MODE", OBJECT_MODE) not in OBJECT_MODE_IDS:
            raise ValueError("Bookmark contains an unknown test geometry mode.")
        graph_expression = str(settings.get("COMPLEX_FUNCTION_EXPRESSION", COMPLEX_FUNCTION_EXPRESSION))
        graph_expression_body = compile_complex_graph_expression(graph_expression)
        graph_coloring = settings.get("COMPLEX_GRAPH_COLORING_MODE", COMPLEX_GRAPH_COLORING_MODE)
        if graph_coloring not in COMPLEX_GRAPH_COLORING_MODE_IDS:
            raise ValueError("Bookmark contains an unknown complex graph coloring mode.")
        if settings.get("SCENE_AXIS_DISPLAY", SCENE_AXIS_DISPLAY) not in SCENE_AXIS_DISPLAY_IDS:
            raise ValueError("Bookmark contains an unknown coordinate-axis display mode.")
        if settings.get("FRACTAL_TYPE", FRACTAL_TYPE) not in FRACTAL_TYPE_IDS:
            raise ValueError("Bookmark contains an unknown fractal equation.")
        q_vectors = {}
        for key, default in (("QUATERNION_Z0", QUATERNION_Z0), ("QUATERNION_C", QUATERNION_C)):
            raw_vector = settings.get(key, default)
            if not isinstance(raw_vector, (list, tuple)) or len(raw_vector) != 4:
                raise ValueError(f"Bookmark {key} must contain four coordinates.")
            parsed_vector = tuple(float(v) for v in raw_vector)
            if not all(math.isfinite(v) for v in parsed_vector):
                raise ValueError(f"Bookmark {key} contains a non-finite coordinate.")
            q_vectors[key] = tuple(max(-2.0, min(2.0, v)) for v in parsed_vector)
        color = settings.get("CUSTOM_COLOR", CUSTOM_COLOR)
        if not isinstance(color, (list, tuple)) or len(color) != 3:
            raise ValueError("Bookmark tint must contain three RGB values.")
        raw_color = tuple(float(c) for c in color)
        if not all(math.isfinite(c) for c in raw_color):
            raise ValueError("Bookmark tint contains an invalid RGB value.")
        color = tuple(max(0.0, min(1.0, c)) for c in raw_color)
        saved_light = bookmark.get("light_position")
        if saved_light is not None:
            if not isinstance(saved_light, (list, tuple)) or len(saved_light) != 4:
                raise ValueError("Bookmark light position must contain four coordinates.")
            if not all(math.isfinite(float(v)) for v in saved_light):
                raise ValueError("Bookmark light position contains a non-finite coordinate.")

        # Validate a candidate configuration before committing anything, so a
        # corrupt or hand-edited bookmark cannot leave half-applied settings.
        candidate = {name: globals()[name] for name in SETTING_NAMES}
        candidate.update(updates)
        validate_settings(candidate)

        # Validate and normalize optional world-interaction fields before committing.
        user_color_raw = settings.get("USER_SPHERE_COLOR", USER_SPHERE_COLOR)
        if not isinstance(user_color_raw, (list, tuple)) or len(user_color_raw) != 3:
            raise ValueError("Bookmark observer-sphere color must contain three RGB values.")
        user_color = tuple(max(0.0, min(1.0, float(v))) for v in user_color_raw)
        point_raw = settings.get("DIVIDER_POINT", DIVIDER_POINT)
        normal_raw = settings.get("DIVIDER_NORMAL", DIVIDER_NORMAL)
        if not isinstance(point_raw, (list, tuple)) or len(point_raw) != 4:
            raise ValueError("Bookmark divider point must contain four coordinates.")
        if not isinstance(normal_raw, (list, tuple)) or len(normal_raw) != 4:
            raise ValueError("Bookmark divider normal must contain four coordinates.")
        point_values = tuple(max(-3.0, min(3.0, float(v))) for v in point_raw)
        normal_values = np.asarray([float(v) for v in normal_raw], dtype=np.float64)
        if not np.isfinite(normal_values).all() or not all(math.isfinite(v) for v in point_values):
            raise ValueError("Bookmark divider point/normal contains non-finite values.")
        normal_length = float(np.linalg.norm(normal_values))
        if normal_length < 1e-8:
            normal_values = np.asarray((0.0, 1.0, 0.0, 0.0))
        else:
            normal_values /= normal_length
        globals().update(updates)
        PALETTE_POINT = (float(PALETTE_POINT_X), float(PALETTE_POINT_Y), float(PALETTE_POINT_Z), float(PALETTE_POINT_W))
        COLOR_MODE = settings.get("COLOR_MODE", COLOR_MODE)
        ESCAPE_THRESHOLD_MODE = settings.get("ESCAPE_THRESHOLD_MODE", ESCAPE_THRESHOLD_MODE)
        PALETTE_STYLE = settings.get("PALETTE_STYLE", PALETTE_STYLE)
        GHOST_PALETTE_STYLE = settings.get("GHOST_PALETTE_STYLE", GHOST_PALETTE_STYLE)
        WORLD_UP_LOCK = bool(settings.get("WORLD_UP_LOCK", WORLD_UP_LOCK))
        USER_SPHERE_ENABLED = bool(settings.get("USER_SPHERE_ENABLED", USER_SPHERE_ENABLED))
        USER_SPHERE_COLOR = user_color
        USER_SPHERE_RADIUS = max(0.01, min(0.18, float(settings.get("USER_SPHERE_RADIUS", USER_SPHERE_RADIUS))))
        USER_SPHERE_DISTANCE = max(0.02, min(0.35, float(settings.get("USER_SPHERE_DISTANCE", USER_SPHERE_DISTANCE))))
        DIVIDER_ENABLED = bool(settings.get("DIVIDER_ENABLED", DIVIDER_ENABLED))
        DIVIDER_POINT = point_values
        DIVIDER_NORMAL = tuple(float(v) for v in normal_values)
        DIVIDER_KEEP_POSITIVE = bool(settings.get("DIVIDER_KEEP_POSITIVE", DIVIDER_KEEP_POSITIVE))
        CUSTOM_COLOR = color
        ANTI_ALIASING = bool(settings.get("ANTI_ALIASING", ANTI_ALIASING))
        SCREENSHOT_RELATIVE_RESOLUTION_ENABLED = bool(settings.get("SCREENSHOT_RELATIVE_RESOLUTION_ENABLED", SCREENSHOT_RELATIVE_RESOLUTION_ENABLED))
        METALLIC_ENABLED = bool(settings.get("METALLIC_ENABLED", METALLIC_ENABLED))
        METALLIC_REFLECTION_STRENGTH = max(0.0, min(3.0, float(settings.get("METALLIC_REFLECTION_STRENGTH", METALLIC_REFLECTION_STRENGTH))))
        METALLIC_GLOSSINESS = max(8.0, min(96.0, float(settings.get("METALLIC_GLOSSINESS", METALLIC_GLOSSINESS))))
        MATERIAL_MODE = settings.get("MATERIAL_MODE", MATERIAL_MODE)
        PROJECTION_MODE = settings.get("PROJECTION_MODE", PROJECTION_MODE)
        PROJECTION_MORPH = max(0.0, min(2.0, float(settings.get("PROJECTION_MORPH", PROJECTION_MORPH))))
        OBJECT_MODE = settings.get("OBJECT_MODE", OBJECT_MODE)
        COMPLEX_FUNCTION_EXPRESSION = graph_expression
        COMPLEX_GRAPH_GLSL_BODY = graph_expression_body
        COMPLEX_GRAPH_COLORING_MODE = graph_coloring
        axis_display = settings.get("SCENE_AXIS_DISPLAY", SCENE_AXIS_DISPLAY)
        SCENE_AXIS_DISPLAY = axis_display if axis_display in SCENE_AXIS_DISPLAY_IDS else "Off"
        COMPLEX_GRAPH_INPUT_LINES = bool(settings.get("COMPLEX_GRAPH_INPUT_LINES", COMPLEX_GRAPH_INPUT_LINES))
        COMPLEX_GRAPH_LINE_DETAIL = max(1.0, min(30.0, float(settings.get("COMPLEX_GRAPH_LINE_DETAIL", COMPLEX_GRAPH_LINE_DETAIL))))
        GHOST_OVERLAY_ENABLED = bool(settings.get("GHOST_OVERLAY_ENABLED", GHOST_OVERLAY_ENABLED))
        self.complex_function_var.set(COMPLEX_FUNCTION_EXPRESSION)
        if hasattr(self, "complex_graph_coloring_var"):
            self.complex_graph_coloring_var.set(COMPLEX_GRAPH_COLORING_MODE)
        self.scene_axis_display_var.set(SCENE_AXIS_DISPLAY)
        if hasattr(self, "ghost_overlay_var"):
            self.ghost_overlay_var.set(GHOST_OVERLAY_ENABLED)
            self.ghost_overlay_strength_var.set(GHOST_OVERLAY_STRENGTH)
            self.ghost_overlay_angle_var.set(GHOST_OVERLAY_ANGLE)
            self.ghost_overlay_ray_count_var.set(GHOST_OVERLAY_RAY_COUNT)
            self.ghost_overlay_angle_label.configure(text=f"{GHOST_OVERLAY_ANGLE:.1f}°")
            self.ghost_overlay_ray_count_label.configure(text=str(GHOST_OVERLAY_RAY_COUNT))
        if hasattr(self, "surface_glow_var"):
            self.surface_glow_var.set(SURFACE_GLOW)
        self.complex_graph_input_lines_var.set(COMPLEX_GRAPH_INPUT_LINES)
        self.complex_graph_line_detail_var.set(COMPLEX_GRAPH_LINE_DETAIL)
        if hasattr(self, "complex_graph_line_detail_label"):
            self.complex_graph_line_detail_label.configure(text=f"{COMPLEX_GRAPH_LINE_DETAIL:.1f}")
        globals()["FRACTAL_TYPE"] = settings.get("FRACTAL_TYPE", FRACTAL_TYPE)
        globals()["QUATERNION_Z0"] = q_vectors["QUATERNION_Z0"]
        globals()["QUATERNION_C"] = q_vectors["QUATERNION_C"]
        GEOMETRY_RADIUS = max(0.15, min(1.4, float(settings.get("GEOMETRY_RADIUS", GEOMETRY_RADIUS))))
        GEOMETRY_RADIUS_2 = max(0.15, min(1.4, float(settings.get("GEOMETRY_RADIUS_2", GEOMETRY_RADIUS_2))))
        GEOMETRY_THICKNESS = max(0.02, min(0.50, float(settings.get("GEOMETRY_THICKNESS", GEOMETRY_THICKNESS))))
        MENGER_ITERATIONS = max(1, min(7, int(settings.get("MENGER_ITERATIONS", MENGER_ITERATIONS))))
        SCENE_OBJECTS = sanitize_scene_objects(settings.get("SCENE_OBJECTS", SCENE_OBJECTS))
        preview_mode = settings.get("PREVIEW_TRAVERSAL_MODE", PREVIEW_TRAVERSAL_MODE)
        PREVIEW_TRAVERSAL_MODE = preview_mode if preview_mode in PREVIEW_TRAVERSAL_MODES else PREVIEW_TRAVERSAL_MODES[0]
        FLOOR_ENABLED = bool(settings.get("FLOOR_ENABLED", FLOOR_ENABLED))
        floor_color = settings.get("FLOOR_COLOR", FLOOR_COLOR)
        if isinstance(floor_color, (list, tuple)) and len(floor_color) == 3:
            FLOOR_COLOR = tuple(max(0.0, min(1.0, float(c))) for c in floor_color)
        floor_mode = settings.get("FLOOR_MATERIAL_MODE", FLOOR_MATERIAL_MODE)
        FLOOR_MATERIAL_MODE = floor_mode if floor_mode in FLOOR_MATERIAL_MODE_IDS else "Standard"
        FLOOR_ROUGHNESS = max(0.0, min(1.0, float(settings.get("FLOOR_ROUGHNESS", FLOOR_ROUGHNESS))))
        FLOOR_REFLECTION_STRENGTH = max(0.0, min(3.0, float(settings.get("FLOOR_REFLECTION_STRENGTH", FLOOR_REFLECTION_STRENGTH))))
        FLOOR_SHADOWS_ENABLED = bool(settings.get("FLOOR_SHADOWS_ENABLED", FLOOR_SHADOWS_ENABLED))
        GEOMETRY_RADIUS, GEOMETRY_RADIUS_2, GEOMETRY_THICKNESS = clamp_geometry_parameters(
            OBJECT_MODE, GEOMETRY_RADIUS, GEOMETRY_RADIUS_2, GEOMETRY_THICKNESS,
        )
        self._restore_camera_lens_settings(settings)
        MATERIAL_ROUGHNESS = max(0.0, min(1.0, float(settings.get("MATERIAL_ROUGHNESS", MATERIAL_ROUGHNESS))))
        MATERIAL_IOR = max(1.0, min(2.6, float(settings.get("MATERIAL_IOR", MATERIAL_IOR))))
        MATERIAL_TRANSMISSION = max(0.0, min(1.0, float(settings.get("MATERIAL_TRANSMISSION", MATERIAL_TRANSMISSION))))
        GLASS_PATH_STEPS = max(12, min(192, int(settings.get("GLASS_PATH_STEPS", GLASS_PATH_STEPS))))
        GLASS_ITERATION_CAP = max(16, min(256, int(settings.get("GLASS_ITERATION_CAP", GLASS_ITERATION_CAP))))
        MULTI_BOUNCE_ENABLED = bool(settings.get("MULTI_BOUNCE_ENABLED", MULTI_BOUNCE_ENABLED))
        MAX_OPTICAL_BOUNCES = max(1, min(16, int(settings.get("MAX_OPTICAL_BOUNCES", MAX_OPTICAL_BOUNCES))))
        SMOOTH_ESCAPE_COLORING = bool(settings.get("SMOOTH_ESCAPE_COLORING", SMOOTH_ESCAPE_COLORING))
        DISTANCE_ESTIMATION_ENABLED = bool(settings.get("DISTANCE_ESTIMATION_ENABLED", DISTANCE_ESTIMATION_ENABLED))
        DISTANCE_ESTIMATION_HIT_THRESHOLD = max(0.0001, min(0.05, float(settings.get("DISTANCE_ESTIMATION_HIT_THRESHOLD", DISTANCE_ESTIMATION_HIT_THRESHOLD))))
        SMOOTH_COLOR_SCALE = max(0.05, min(20.0, float(settings.get("SMOOTH_COLOR_SCALE", SMOOTH_COLOR_SCALE))))
        FIXED_UNIFORMS.update(build_fixed_uniforms())
        self._sync_controls_from_globals(bookmark.get("light_position"))
        self.settings_changed = True
        if isinstance(bookmark.get("light_position"), list) and len(bookmark["light_position"]) == 4:
            self.light_position_changed = True

    def teleport_to_bookmark(self):
        bookmark = self._selected_bookmark()
        if bookmark is None:
            messagebox.showinfo("No viewpoint selected", "Save or select a viewpoint first.", parent=self.window)
            return
        try:
            self._apply_bookmark_settings(bookmark)
            if self.on_teleport is not None:
                self.on_teleport(bookmark)
        except (ValueError, TypeError, KeyError) as error:
            messagebox.showerror("Could not load viewpoint", str(error), parent=self.window)
            return
        self.status.set(f'Teleported to "{bookmark["name"]}" and restored its view/material settings.')

    def apply_bookmark_settings(self):
        bookmark = self._selected_bookmark()
        if bookmark is None:
            messagebox.showinfo("No viewpoint selected", "Save or select a viewpoint first.", parent=self.window)
            return
        try:
            self._apply_bookmark_settings(bookmark)
        except (ValueError, TypeError, KeyError) as error:
            messagebox.showerror("Could not load bookmark settings", str(error), parent=self.window)
            return
        self.status.set(f'Applied settings from "{bookmark["name"]}" without moving the camera.')

    def load_screenshot_metadata(self):
        """Restore renderer settings and the 4D view from PNG iTXt or JSON sidecar metadata."""
        selected = filedialog.askopenfilename(
            parent=self.window,
            title="Open screenshot metadata",
            filetypes=(("PNG screenshots / JSON metadata", "*.png *.json"),
                       ("PNG screenshots", "*.png"), ("JSON metadata", "*.json"),
                       ("All files", "*.*")),
        )
        if not selected:
            return
        path = Path(selected)
        try:
            metadata = None
            if path.suffix.lower() == ".json":
                metadata = json.loads(path.read_text(encoding="utf-8"))
            else:
                with Image.open(path) as image_file:
                    raw_metadata = image_file.info.get("MandelJuliaMetadata")
                if raw_metadata:
                    metadata = json.loads(raw_metadata)
                if metadata is None:
                    sidecar = path.with_suffix(".json")
                    if sidecar.exists():
                        metadata = json.loads(sidecar.read_text(encoding="utf-8"))
            if not isinstance(metadata, dict) or not isinstance(metadata.get("settings"), dict):
                raise ValueError("The selected file does not contain valid MandelJulia settings metadata.")
            # Validate the complete view before changing any live settings. A PNG
            # without a camera pose is not a restorable renderer snapshot.
            for field, expected_length in (("camera_position", 4), ("light_position", 4)):
                vector = metadata.get(field)
                if not isinstance(vector, (list, tuple)) or len(vector) != expected_length:
                    raise ValueError(f"Screenshot metadata has no valid {field}.")
                if not all(math.isfinite(float(value)) for value in vector):
                    raise ValueError(f"Screenshot metadata contains invalid {field} values.")
            rotation = metadata.get("camera_rotation")
            if (not isinstance(rotation, (list, tuple)) or len(rotation) != 4
                    or any(not isinstance(row, (list, tuple)) or len(row) != 4 for row in rotation)
                    or not all(math.isfinite(float(value)) for row in rotation for value in row)):
                raise ValueError("Screenshot metadata has no valid 4D camera rotation.")
            if not messagebox.askyesno(
                "Restore screenshot view?",
                "Apply the saved renderer settings, 4D camera position/orientation, light position and movement speed?",
                parent=self.window,
            ):
                return
            bookmark = {
                "settings": metadata["settings"],
                "camera_position": metadata.get("camera_position"),
                "camera_rotation": metadata.get("camera_rotation"),
                "light_position": metadata.get("light_position"),
                "move_speed": metadata.get("move_speed", MOVE_SPEED),
            }
            self._apply_bookmark_settings(bookmark)
            if self.on_teleport is not None:
                self.on_teleport(bookmark)
            self.status.set(f"Restored renderer settings and viewpoint from {path.name}.")
        except (OSError, json.JSONDecodeError, ValueError, TypeError, KeyError, OverflowError) as error:
            messagebox.showerror("Could not restore screenshot view", str(error), parent=self.window)

    def delete_selected_bookmark(self):
        bookmark = self._selected_bookmark()
        if bookmark is None:
            return
        if not messagebox.askyesno("Delete bookmark", f'Delete "{bookmark["name"]}"?', parent=self.window):
            return
        self._bookmarks = [item for item in self._bookmarks if item.get("name") != bookmark["name"]]
        try:
            self._write_bookmarks()
        except OSError as error:
            messagebox.showerror("Could not delete bookmark", str(error), parent=self.window)
            self._refresh_bookmark_list(bookmark["name"])
            return
        self._refresh_bookmark_list()
        self.bookmark_notes_var.set("")
        self.status.set(f'Deleted bookmark "{bookmark["name"]}".')


# =============================================================================
# 4. GLSL shader sources: vertex shader
# =============================================================================

VERTEX_SHADER = """
#version 330 core

layout(location = 0) in vec2 aPosition;

void main()
{
    gl_Position = vec4(aPosition, 0.0, 1.0);
}
"""


# =============================================================================
# 5. GLSL shader sources: fragment shader
# =============================================================================

FRAGMENT_SHADER = """
#version 330 core

layout(location = 0) out vec4 FragColor;
layout(location = 1) out vec4 GBufferPositionOutput;
layout(location = 2) out vec4 GBufferNormalOutput;
layout(location = 3) out vec4 GBufferMaterialOutput;
layout(location = 4) out vec4 GBufferAuxOutput;

uniform int uGBufferPass; // 0 legacy forward, 1 primary-hit G-buffer capture
vec4 gBufferPosition = vec4(0.0);
vec4 gBufferNormal = vec4(0.0, 1.0, 0.0, 0.0);
vec4 gBufferMaterial = vec4(-1.0, 0.0, 1.0, 0.0); // category/mode, roughness, IOR/floor mode, transmission
vec4 gBufferAux = vec4(0.0, 1.0, 0.0, 0.0); // reflection strength, shadow visibility, reserved

// Linear primary-ray distance is carried in render-target alpha for the
// independent camera depth-of-field pass.
float gPrimaryDepth = 0.0;

// One per-fragment cache lets the primary-hit normal and smooth palette reuse
// exactly the same fractal recurrence/Jacobian evaluation. The cache is reset
// at the beginning of renderScene(), so it cannot leak between pixels.
int gFractalOrbitCacheValid = 0;
int gFractalOrbitCacheHasNormal = 0;
int gFractalOrbitCacheHasSmooth = 0;
vec4 gFractalOrbitCachePoint = vec4(1e20);
vec4 gFractalOrbitCacheNormal = vec4(0.0, 1.0, 0.0, 0.0);
float gFractalOrbitCacheSmooth = 0.0;

bool fractalOrbitCacheMatches(vec4 p)
{
    return gFractalOrbitCacheValid != 0
        && dot(p - gFractalOrbitCachePoint, p - gFractalOrbitCachePoint) < 1e-10;
}

uniform vec2 uResolution;
uniform vec2 uTileOrigin;
uniform vec2 uTemporalJitter;
// 1.0 for the live viewport. Screenshot exports increase this value when
// the requested output aspect is wider/taller than the live window, extending
// the camera frustum instead of leaving letterboxed black pixels.
uniform float uScreenshotFrameScale;
uniform vec4 uCameraPosition;
uniform mat4 uRotation;
uniform int uProjectionMode; // 0 perspective, 1 orthographic, 2 isometric, 3 oblique, 4 curvilinear, 5 reverse, 6 smooth morph
uniform float uProjectionMorph; // 0 perspective, 1 parallel, 2 reverse
uniform int uDepthOfFieldEnabled;
uniform float uFocusDistance;
uniform float uApertureRadius;
uniform int uDofSamples;
uniform float uChromaticAberration;
uniform float uLensDistortion;
uniform float uLensVignette;
uniform float uExposureEV;
uniform float uCameraContrast;
uniform float uCameraSaturation;
uniform int uToneMapping;

uniform float uFov;
uniform float uCameraZoom;
uniform int uMovementProbeEnabled;
uniform vec4 uMovementProbeDirection;
uniform float uMaxDistance;
uniform float uStepSize;
uniform float uBoundRadius;
uniform float uSceneClipRadius;
uniform int uObjectMode; // 0 fractal, 1 sphere shell, 2 cube shell, 3 torus shell, 4 Menger, 5 multi-object scene, 6 complex function graph
uniform int uComplexGraphColorMode; // 0 complex phase/magnitude, 1 absolute value
uniform int uSceneAxisDisplay; // 0 off, 1 4D axis vectors, 2 translucent coordinate hyperplanes
uniform int uComplexGraphInputLines;
uniform float uComplexGraphLineDetail;
uniform int uGhostOverlayEnabled;
uniform float uGhostOverlayStrength;
uniform float uGhostOverlayAngle;
uniform int uGhostOverlayRayCount;
uniform float uSurfaceGlow;
uniform float uGeometryRadius;
uniform float uGeometryRadius2;
uniform float uGeometryThickness;
uniform int uMengerIterations;
uniform int uSceneObjectCount;
uniform vec4 uSceneObjectPositions[8];
uniform vec4 uSceneObjectMeta[8]; // type, radius/half-width, second radius, shell thickness
uniform vec4 uSceneObjectMaterial[8]; // mode (-1=Global), roughness, IOR, transmission
uniform vec4 uSceneObjectTintStrength[8]; // RGB object tint, per-object reflection strength
uniform int uFloorEnabled;
uniform float uFloorHeight;
uniform vec3 uFloorColor;
uniform int uFloorMaterialMode; // 0 Standard, 1 Metallic, 2 Mirror
uniform float uFloorRoughness;
uniform float uFloorReflectionStrength;
uniform int uFloorShadowsEnabled;
uniform int uEscapeThresholdMode; // 0 fixed |z| radius, 1 parameter-dependent sqrt(4|c|+1)+1
uniform int uPaletteStyle; // 0..6 artistic, 7 normal, 8 point distance, 9 travel distance, 10 complex function, 11 absolute value
uniform vec4 uPalettePoint;
uniform int uGhostPaletteStyle; // 0 neon, 1 fire, 2 ocean, 3 aurora, 4 monochrome
uniform int uUserSphereEnabled;
uniform vec3 uUserSphereColor;
uniform float uUserSphereRadius;
uniform float uUserSphereDistance;
uniform int uDividerEnabled;
uniform vec4 uDividerPoint;
uniform vec4 uDividerNormal;
uniform int uDividerKeepPositive;
uniform float uPreviewStepScale;
uniform float uPreviewLengthScale;
uniform float uEscapeRadiusSquared;
uniform vec2 uParameterOffset;
uniform int uFractalType; // 0 legacy complex-pair 4D, 1 quaternion Mandelbrot, 2 quaternion Julia
uniform vec4 uQuaternionZ0;
uniform vec4 uQuaternionC;

uniform int uMaxSteps;
uniform int uMaxIteration;

uniform vec4 uLightPosition;
uniform float uLightRadius;
uniform int uShadowSteps;
uniform float uShadowBias;
uniform float uDetailScale;
uniform float uNormalEpsilon;
uniform int uShadingIterationLimit;
uniform int uAntiAliasing;
uniform int uMetallicEnabled;
uniform int uColorMode;
uniform vec3 uMonoColor;
uniform float uMetallicReflectionStrength;
uniform float uMetallicGlossiness;
uniform int uMaterialMode; // 0 Standard, 1 Metallic, 2 Dielectric, 3 Glass, 4 Mirror
uniform float uMaterialRoughness;
uniform float uMaterialIor;
uniform float uMaterialTransmission;
uniform int uGlassPathSteps;
uniform int uGlassIterationCap;
uniform int uMultiBounceEnabled;
uniform int uMaxOpticalBounces;
uniform int uSmoothEscapeColoring;
uniform float uSmoothColorScale;
uniform int uDistanceEstimationEnabled;
uniform float uDistanceEstimationHitThreshold;
uniform int uEnableShadows;
uniform int uEnableNormalEstimation;


// ------------------------------------------------------------
// Complex arithmetic and fractal classification
// ------------------------------------------------------------

vec2 cmul(vec2 a, vec2 b)
{
    return vec2(
        a.x * b.x - a.y * b.y,
        a.x * b.y + a.y * b.x
    );
}


// The divider is a clipping half-space, not a shaded material. Rays entering
// the kept side are nudged past the plane; rays leaving it stop just before the
// plane, so no artificial mirror/shadow surface is created at the cut.
vec4 safeDividerNormal()
{
    float n2 = dot(uDividerNormal, uDividerNormal);
    return n2 > 1e-10 ? uDividerNormal * inversesqrt(n2) : vec4(0.0, 1.0, 0.0, 0.0);
}

float dividerSignedDistance(vec4 p)
{
    if (uDividerEnabled == 0) return 1.0;
    float side = dot(p - uDividerPoint, safeDividerNormal());
    return (uDividerKeepPositive != 0) ? side : -side;
}

bool pointIsKept(vec4 p)
{
    return uDividerEnabled == 0 || dividerSignedDistance(p) >= -1e-5;
}

bool clipRayByDivider(vec4 rayOrigin, vec4 rayDirection, inout float tStart, inout float tEnd)
{
    if (uDividerEnabled == 0) return tStart <= tEnd;
    vec4 n = safeDividerNormal();
    float signKeep = (uDividerKeepPositive != 0) ? 1.0 : -1.0;
    float s0 = dividerSignedDistance(rayOrigin);
    float slope = dot(rayDirection, n) * signKeep;
    if (abs(slope) < 1e-8) return s0 >= 0.0 && tStart <= tEnd;
    float crossing = -s0 / slope;
    const float planeNudge = 0.00025;
    if (slope > 0.0)
    {
        if (crossing >= tEnd) return false;
        if (crossing >= tStart) tStart = crossing + planeNudge;
    }
    else
    {
        if (crossing <= tStart) return false;
        if (crossing <= tEnd) tEnd = crossing - planeNudge;
    }
    return tEnd >= tStart;
}

vec4 userSphereCenter()
{
    // The observer marker is behind the camera. It is deliberately excluded
    // from primary rays (the camera must never see its own marker), but can be
    // hit by secondary reflection and shadow rays that travel behind the view.
    vec4 forward = normalize(uRotation * vec4(0.0, 0.0, 1.0, 0.0));
    return uCameraPosition - forward * max(uUserSphereDistance, uUserSphereRadius * 1.25);
}

float intersectUserSphere(vec4 rayOrigin, vec4 rayDirection)
{
    if (uUserSphereEnabled == 0 || !pointIsKept(userSphereCenter())) return -1.0;
    vec4 offset = rayOrigin - userSphereCenter();
    float b = dot(offset, rayDirection);
    float c = dot(offset, offset) - uUserSphereRadius * uUserSphereRadius;
    float discriminant = b * b - c;
    if (discriminant < 0.0) return -1.0;
    float root = sqrt(discriminant);
    float nearT = -b - root;
    float farT = -b + root;
    if (nearT >= 1e-4 && pointIsKept(rayOrigin + rayDirection * nearT)) return nearT;
    if (farT >= 1e-4 && pointIsKept(rayOrigin + rayDirection * farT)) return farT;
    return -1.0;
}

vec3 shadeUserSphere(vec4 p)
{
    vec4 normal = normalize(p - userSphereCenter());
    vec4 lightDirection = normalize(uLightPosition - p);
    float diffuse = max(dot(normal, lightDirection), 0.0);
    if (uDividerEnabled != 0 && !pointIsKept(uLightPosition)) diffuse = 0.0;
    vec4 viewDirection = normalize(uCameraPosition - p);
    vec4 halfVector = normalize(lightDirection + viewDirection);
    float specular = pow(max(dot(normal, halfVector), 0.0), 48.0);
    if (uDividerEnabled != 0 && !pointIsKept(uLightPosition)) specular = 0.0;
    return uUserSphereColor * (0.22 + 0.78 * diffuse) + vec3(0.8, 0.86, 1.0) * specular * 0.7;
}

float escapeThresholdSquared(vec2 c)
{
    if (uEscapeThresholdMode == 1)
    {
        float threshold = sqrt(4.0 * length(c) + 1.0) + 1.0;
        return threshold * threshold;
    }
    return max(uEscapeRadiusSquared, 1e-6);
}

// Quaternion convention: q = (x, y, z, w), with xyz the vector part and w
// the real/scalar part. Hamilton multiplication gives q*q = (2*w*v, w²-|v|²).
// Squaring a quaternion has this compact exact form because v cross v = 0.
vec4 quaternionSquare(vec4 q)
{
    return vec4(2.0 * q.w * q.xyz, q.w * q.w - dot(q.xyz, q.xyz));
}

mat4 quaternionSquareJacobian(vec4 q)
{
    // Jacobian of quaternionSquare with component order (x,y,z,w).
    return mat4(
        vec4(2.0*q.w, 0.0, 0.0, -2.0*q.x),
        vec4(0.0, 2.0*q.w, 0.0, -2.0*q.y),
        vec4(0.0, 0.0, 2.0*q.w, -2.0*q.z),
        vec4(2.0*q.x, 2.0*q.y, 2.0*q.z, 2.0*q.w)
    );
}

float escapeThresholdSquared(vec4 c)
{
    if (uEscapeThresholdMode == 1)
    {
        float threshold = sqrt(4.0 * length(c) + 1.0) + 1.0;
        return threshold * threshold;
    }
    return max(uEscapeRadiusSquared, 1e-6);
}

void initializeQuaternionOrbit(vec4 point, out vec4 q, out vec4 c)
{
    vec4 offset = vec4(uParameterOffset, 0.0, 0.0);
    if (uFractalType == 1)
    {
        // Quaternion Mandelbrot: point is c; the initial q0 is the 4D background.
        q = uQuaternionZ0;
        c = point + offset;
    }
    else
    {
        // Quaternion Julia: point is q0; c is the fixed 4D background parameter.
        q = point;
        c = uQuaternionC + offset;
    }
}

// p.xy = initial z
// p.zw = complex parameter c
//
// Returns -1 for a bounded orbit, otherwise the escape
// iteration number.
int testFractalLimit(vec4 p, int iterationLimit)
{
    if (!pointIsKept(p)) return 0;

    if (uFractalType != 0)
    {
        vec4 q, c;
        initializeQuaternionOrbit(p, q, c);
        float thresholdSquared = escapeThresholdSquared(c);
        for (int i = 0; i < iterationLimit; ++i)
        {
            q = quaternionSquare(q) + c;
            float mag2 = dot(q, q);
            if (mag2 > thresholdSquared || any(isnan(q)) || any(isinf(q)))
                return i;
        }
        return -1;
    }

    // Legacy complex-pair 4D mode: p.xy is z0, p.zw is c.
    vec2 z = p.xy;
    vec2 c = p.zw + uParameterOffset;
    float thresholdSquared = escapeThresholdSquared(c);
    for (int i = 0; i < iterationLimit; ++i)
    {
        z = cmul(z, z) + c;
        if (dot(z, z) > thresholdSquared || any(isnan(z)) || any(isinf(z)))
            return i;
    }
    return -1;
}

int testFractal(vec4 p)
{
    return testFractalLimit(p, uMaxIteration);
}

// Classify and estimate distance in a SINGLE orbit pass. The earlier version
// classified a point and then re-ran the same full orbit inside estimateOrbitDistance.
// This fused variant adds derivative arithmetic only when the DE option is enabled,
// but avoids the duplicate recurrence loop. The resulting DE remains a heuristic
// for this custom four-dimensional set, not a certified lower distance bound.
int testFractalWithDistance(vec4 p, int iterationLimit, out float distanceEstimate,
                            out mat4 orbitDerivative, out vec4 orbitState,
                            out bool orbitJacobianValid)
{
    if (!pointIsKept(p))
    {
        distanceEstimate = 0.0;
        orbitDerivative = mat4(0.0);
        orbitState = vec4(0.0);
        orbitJacobianValid = false;
        return 0;
    }
    distanceEstimate = 0.0;
    orbitDerivative = mat4(0.0);
    orbitState = vec4(0.0);
    orbitJacobianValid = false;

    if (uFractalType != 0)
    {
        vec4 q, c;
        initializeQuaternionOrbit(p, q, c);
        float thresholdSquared = escapeThresholdSquared(c);
        // Julia starts from the point, so dq0/dp is identity. Mandelbrot starts
        // from a fixed q0 and varies c, so dq0/dc is zero and +I is added each step.
        mat4 derivative = (uFractalType == 2) ? mat4(1.0) : mat4(0.0);
        mat4 normalDerivative = derivative;
        vec4 normalState = q;
        bool normalCaptured = false;
        int normalLimit = max(1, min(iterationLimit, uShadingIterationLimit));
        for (int i = 0; i < iterationLimit; ++i)
        {
            mat4 jacobian = quaternionSquareJacobian(q);
            if (uFractalType == 1)
                derivative = jacobian * derivative + mat4(1.0);
            else
                derivative = jacobian * derivative;
            q = quaternionSquare(q) + c;
            float mag2 = dot(q, q);
            if (!normalCaptured && i + 1 >= normalLimit)
            {
                normalDerivative = derivative;
                normalState = q;
                normalCaptured = true;
            }
            if (mag2 > thresholdSquared || any(isnan(q)) || any(isinf(q)))
            {
                float mag = sqrt(max(mag2, 1e-12));
                float derivativeSquared = dot(derivative[0], derivative[0])
                    + dot(derivative[1], derivative[1])
                    + dot(derivative[2], derivative[2])
                    + dot(derivative[3], derivative[3]);
                if (derivativeSquared > 1e-20 && !isnan(derivativeSquared)
                    && !isinf(derivativeSquared) && mag > 1.00001)
                {
                    float estimate = 0.5 * mag * log(mag) * inversesqrt(derivativeSquared);
                    if (!isnan(estimate) && !isinf(estimate)) distanceEstimate = max(estimate, 0.0);
                }
                orbitDerivative = derivative;
                orbitState = q;
                orbitJacobianValid = true;
                return i;
            }
        }
        orbitDerivative = normalCaptured ? normalDerivative : derivative;
        orbitState = normalCaptured ? normalState : q;
        orbitJacobianValid = true;
        return -1;
    }

    // Legacy complex-pair mode keeps its original derivative estimate.
    vec2 z = p.xy;
    vec2 c = p.zw + uParameterOffset;
    float thresholdSquared = escapeThresholdSquared(c);
    vec2 derivativeZ0 = vec2(1.0, 0.0);
    vec2 derivativeC = vec2(0.0);
    vec2 normalDerivativeZ0 = derivativeZ0;
    vec2 normalDerivativeC = derivativeC;
    vec2 normalStateLegacy = z;
    bool normalCapturedLegacy = false;
    int normalLimitLegacy = max(1, min(iterationLimit, uShadingIterationLimit));
    for (int i = 0; i < iterationLimit; ++i)
    {
        vec2 oldZ = z;
        derivativeZ0 = 2.0 * cmul(oldZ, derivativeZ0);
        derivativeC = 2.0 * cmul(oldZ, derivativeC) + vec2(1.0, 0.0);
        z = cmul(oldZ, oldZ) + c;
        float mag2 = dot(z, z);
        if (!normalCapturedLegacy && i + 1 >= normalLimitLegacy)
        {
            normalDerivativeZ0 = derivativeZ0;
            normalDerivativeC = derivativeC;
            normalStateLegacy = z;
            normalCapturedLegacy = true;
        }
        if (mag2 > thresholdSquared || any(isnan(z)) || any(isinf(z)))
        {
            float mag = sqrt(max(mag2, 1e-12));
            float gradientSquared = dot(derivativeZ0, derivativeZ0) + dot(derivativeC, derivativeC);
            if (gradientSquared > 1e-20 && !isnan(gradientSquared) && !isinf(gradientSquared) && mag > 1.00001)
            {
                float estimate = 0.5 * mag * log(mag) * inversesqrt(gradientSquared);
                if (!isnan(estimate) && !isinf(estimate)) distanceEstimate = max(estimate, 0.0);
            }
            orbitDerivative = mat4(0.0);
            orbitDerivative[0] = vec4(derivativeZ0, 0.0, 0.0);
            orbitDerivative[1] = vec4(-derivativeZ0.y, derivativeZ0.x, 0.0, 0.0);
            orbitDerivative[2] = vec4(derivativeC, 0.0, 0.0);
            orbitDerivative[3] = vec4(-derivativeC.y, derivativeC.x, 0.0, 0.0);
            orbitState = vec4(z, 0.0, 0.0);
            orbitJacobianValid = true;
            return i;
        }
    }
    vec2 finalDerivativeZ0 = normalCapturedLegacy ? normalDerivativeZ0 : derivativeZ0;
    vec2 finalDerivativeC = normalCapturedLegacy ? normalDerivativeC : derivativeC;
    orbitDerivative = mat4(0.0);
    orbitDerivative[0] = vec4(finalDerivativeZ0, 0.0, 0.0);
    orbitDerivative[1] = vec4(-finalDerivativeZ0.y, finalDerivativeZ0.x, 0.0, 0.0);
    orbitDerivative[2] = vec4(finalDerivativeC, 0.0, 0.0);
    orbitDerivative[3] = vec4(-finalDerivativeC.y, finalDerivativeC.x, 0.0, 0.0);
    orbitState = vec4(normalCapturedLegacy ? normalStateLegacy : z, 0.0, 0.0);
    orbitJacobianValid = true;
    return -1;
}

// Compatibility overload for shadow and secondary-ray call sites that only
// need the distance estimate, not the surface normal cache.
int testFractalWithDistance(vec4 p, int iterationLimit, out float distanceEstimate)
{
    mat4 unusedDerivative;
    vec4 unusedState;
    bool unusedValid;
    return testFractalWithDistance(p, iterationLimit, distanceEstimate,
                                   unusedDerivative, unusedState, unusedValid);
}

// Analyse a fractal point once and derive both the smooth orbit signal and
// an approximate 4D inward normal from the same recurrence.
//
// The normal is the negative gradient of the terminal orbit magnitude:
//   legacy complex-pair: J^T * (z / |z|)
//   quaternion:          J^T * (q / |q|)
// The Jacobian is propagated alongside the orbit. This replaces the eight
// independent inside/outside orbit evaluations formerly used by estimateNormal.
// It is an orbit-gradient normal approximation, not a mathematically certified
// normal to the infinitely iterated Julia/Mandelbrot boundary. A finite-
// difference fallback remains available if the Jacobian degenerates.
// Convert the Jacobian already produced by the ray-march distance estimator
// into the same inward orbit-gradient normal used by the post-hit analyser.
// Quaternion mode uses the full 4x4 Jacobian; legacy complex-pair mode packs
// the four real input derivatives into the matrix columns' xy components.
vec4 orbitNormalFromJacobian(vec4 state, mat4 derivative, out bool valid)
{
    valid = false;
    vec4 gradient;
    if (uFractalType != 0)
    {
        float state2 = dot(state, state);
        if (state2 <= 1e-18 || isnan(state2) || isinf(state2))
            return vec4(0.0, 1.0, 0.0, 0.0);
        vec4 radial = state * inversesqrt(state2);
        gradient = transpose(derivative) * radial;
    }
    else
    {
        float state2 = dot(state.xy, state.xy);
        if (state2 <= 1e-18 || isnan(state2) || isinf(state2))
            return vec4(0.0, 1.0, 0.0, 0.0);
        vec2 radial = state.xy * inversesqrt(state2);
        gradient = vec4(
            dot(radial, derivative[0].xy),
            dot(radial, derivative[1].xy),
            dot(radial, derivative[2].xy),
            dot(radial, derivative[3].xy)
        );
    }
    float gradient2 = dot(gradient, gradient);
    if (gradient2 > 1e-18 && !isnan(gradient2) && !isinf(gradient2)
        && !any(isnan(gradient)) && !any(isinf(gradient)))
    {
        valid = true;
        return -gradient * inversesqrt(gradient2);
    }
    return vec4(0.0, 1.0, 0.0, 0.0);
}

void cacheFractalNormalFromJacobian(vec4 p, vec4 state, mat4 derivative)
{
    bool valid;
    vec4 normal = orbitNormalFromJacobian(state, derivative, valid);
    if (valid)
    {
        gFractalOrbitCachePoint = p;
        gFractalOrbitCacheNormal = normal;
        gFractalOrbitCacheHasNormal = 1;
        gFractalOrbitCacheValid = 1;
    }
}

void analyzeFractalOrbitData(vec4 p, bool needNormal, bool needSmooth,
                             out float smoothValue, out vec4 inwardNormal,
                             out bool normalValid)
{
    smoothValue = 0.0;
    inwardNormal = vec4(0.0, 1.0, 0.0, 0.0);
    normalValid = false;
    if (!pointIsKept(p)) return;

    const int colorIterations = 96;
    int normalLimit = max(1, min(uMaxIteration, uShadingIterationLimit));
    int analysisLimit = 1;
    if (needNormal) analysisLimit = max(analysisLimit, normalLimit);
    if (needSmooth) analysisLimit = max(analysisLimit, colorIterations);
    float magnitudeSum = 0.0;
    bool smoothEscaped = false;
    bool normalCaptured = false;

    if (uFractalType != 0)
    {
        vec4 q, c;
        initializeQuaternionOrbit(p, q, c);
        float thresholdSquared = escapeThresholdSquared(c);
        // Quaternion Julia varies q0 (identity initial derivative); quaternion
        // Mandelbrot varies c (zero initial derivative plus I each step).
        mat4 derivative = (uFractalType == 2) ? mat4(1.0) : mat4(0.0);

        for (int i = 0; i < analysisLimit; ++i)
        {
            if (needNormal && !normalCaptured)
            {
                mat4 stepJacobian = quaternionSquareJacobian(q);
                if (uFractalType == 1)
                    derivative = stepJacobian * derivative + mat4(1.0);
                else
                    derivative = stepJacobian * derivative;
            }

            q = quaternionSquare(q) + c;
            float mag2 = max(dot(q, q), 1e-12);
            bool escaped = mag2 > thresholdSquared || any(isnan(q)) || any(isinf(q));

            if (needSmooth && !smoothEscaped && i < colorIterations)
            {
                if (escaped)
                {
                    float mag = sqrt(mag2);
                    float smoothI = float(i) + 1.0
                        - log(max(log(mag), 1e-5)) / log(2.0);
                    smoothValue = max(smoothI, 0.0) + 0.075 * magnitudeSum;
                    smoothEscaped = true;
                }
                else
                {
                    magnitudeSum += min(mag2 / thresholdSquared, 1.0);
                }
            }

            // Capture the Jacobian at the same shading iteration limit used by
            // the previous finite-difference normal estimator. If this orbit
            // escapes earlier (e.g. on secondary paths), use that escape state.
            if (needNormal && !normalCaptured
                && (escaped || i + 1 >= normalLimit))
            {
                vec4 radial = q * inversesqrt(max(mag2, 1e-12));
                vec4 gradient = transpose(derivative) * radial;
                float gradient2 = dot(gradient, gradient);
                if (gradient2 > 1e-18 && !isnan(gradient2) && !isinf(gradient2)
                    && !any(isnan(gradient)) && !any(isinf(gradient)))
                {
                    inwardNormal = -gradient * inversesqrt(gradient2);
                    normalValid = true;
                }
                normalCaptured = true;
            }
            if ((!needNormal || normalCaptured)
                && (!needSmooth || smoothEscaped || i + 1 >= colorIterations))
                break;
        }

        if (needSmooth && !smoothEscaped)
            smoothValue = magnitudeSum / float(colorIterations) * 12.0;
        return;
    }

    // Legacy complex-pair 4D mode: p.xy is z0 and p.zw is c. The two complex
    // derivatives encode all four real input columns of the 2x4 Jacobian.
    vec2 z = p.xy;
    vec2 c = p.zw + uParameterOffset;
    float thresholdSquared = escapeThresholdSquared(c);
    vec2 derivativeZ0 = vec2(1.0, 0.0);
    vec2 derivativeC = vec2(0.0);

    for (int i = 0; i < analysisLimit; ++i)
    {
        vec2 oldZ = z;
        if (needNormal && !normalCaptured)
        {
            derivativeZ0 = 2.0 * cmul(oldZ, derivativeZ0);
            derivativeC = 2.0 * cmul(oldZ, derivativeC) + vec2(1.0, 0.0);
        }
        z = cmul(oldZ, oldZ) + c;
        float mag2 = max(dot(z, z), 1e-12);
        bool escaped = mag2 > thresholdSquared || any(isnan(z)) || any(isinf(z));

        if (needSmooth && !smoothEscaped && i < colorIterations)
        {
            if (escaped)
            {
                float mag = sqrt(mag2);
                float smoothI = float(i) + 1.0
                    - log(max(log(mag), 1e-5)) / log(2.0);
                smoothValue = max(smoothI, 0.0) + 0.075 * magnitudeSum;
                smoothEscaped = true;
            }
            else
            {
                magnitudeSum += min(mag2 / thresholdSquared, 1.0);
            }
        }

        if (needNormal && !normalCaptured
            && (escaped || i + 1 >= normalLimit))
        {
            vec2 radial = z * inversesqrt(max(mag2, 1e-12));
            vec2 rotatedZ0 = vec2(-derivativeZ0.y, derivativeZ0.x);
            vec2 rotatedC = vec2(-derivativeC.y, derivativeC.x);
            vec4 gradient = vec4(
                dot(radial, derivativeZ0), dot(radial, rotatedZ0),
                dot(radial, derivativeC), dot(radial, rotatedC)
            );
            float gradient2 = dot(gradient, gradient);
            if (gradient2 > 1e-18 && !isnan(gradient2) && !isinf(gradient2)
                && !any(isnan(gradient)) && !any(isinf(gradient)))
            {
                inwardNormal = -gradient * inversesqrt(gradient2);
                normalValid = true;
            }
            normalCaptured = true;
        }
        if ((!needNormal || normalCaptured)
            && (!needSmooth || smoothEscaped || i + 1 >= colorIterations))
            break;
    }

    if (needSmooth && !smoothEscaped)
        smoothValue = magnitudeSum / float(colorIterations) * 12.0;
}

void cacheFractalOrbitData(vec4 p, bool needNormal, bool needSmooth)
{
    bool haveMarchNormal = needNormal && fractalOrbitCacheMatches(p)
        && gFractalOrbitCacheHasNormal != 0;
    float smoothValue;
    vec4 inwardNormal;
    bool normalValid;
    analyzeFractalOrbitData(p, needNormal && !haveMarchNormal, needSmooth,
                            smoothValue, inwardNormal, normalValid);
    if (!haveMarchNormal && needNormal && normalValid)
        gFractalOrbitCacheNormal = inwardNormal;
    if (needNormal && !haveMarchNormal)
        gFractalOrbitCacheHasNormal = normalValid ? 1 : 0;
    if (needSmooth)
    {
        gFractalOrbitCacheSmooth = smoothValue;
        gFractalOrbitCacheHasSmooth = 1;
    }
    gFractalOrbitCachePoint = p;
    gFractalOrbitCacheValid = 1;
}

// Signed distance to a hollow 4D shell. The absolute value around the ideal
// surface distance creates a shell of total width uGeometryThickness, leaving
// the centre hollow for sphere/cube and the Clifford-torus tube cross-section.
// The fields are distance-like and allow fast sphere tracing without fractal
// iteration. uGeometryRadius means sphere radius, cube half-width, or first
// Clifford major radius; uGeometryRadius2 is the second Clifford major radius.
float primitiveShellDistance(vec4 p, int objectType, float radius, float radius2, float thickness)
{
    float halfThickness = max(0.5 * thickness, 0.001);
    float r1 = max(radius, 0.05);
    if (objectType == 1)
        return abs(length(p) - r1) - halfThickness;
    if (objectType == 2)
    {
        vec4 q = abs(p) - vec4(r1);
        float outsideDistance = length(max(q, vec4(0.0)));
        float insideDistance = min(max(max(q.x, q.y), max(q.z, q.w)), 0.0);
        return abs(outsideDistance + insideDistance) - halfThickness;
    }
    if (objectType == 3)
    {
        float rhoA = length(p.xy);
        float rhoB = length(p.zw);
        vec2 radialOffset = vec2(rhoA - r1, rhoB - max(radius2, 0.05));
        return abs(length(radialOffset)) - halfThickness;
    }
    return 1e6;
}

float primitiveShellBoundRadius(int objectType, float radius, float radius2, float thickness)
{
    float h = 0.5 * max(thickness, 0.0);
    if (objectType == 1) return max(radius, 0.05) + h;
    if (objectType == 2) return 2.0 * (max(radius, 0.05) + h);
    return length(vec2(max(radius, 0.05), max(radius2, 0.05))) + h;
}


// Complex dual numbers carry the function value and its two real partial
// derivatives. This supports holomorphic and non-holomorphic expressions alike.
struct ComplexDual { vec2 value; vec2 dx; vec2 dy; };
int gGhostRayPass = 0; // -1 / +1: sign of missing camera-space 4D axis
float gGhostRayAngleFraction = 1.0; // sample fraction of the requested ghost angle
int gComplexGraphCacheValid = 0;
vec4 gComplexGraphCachePoint = vec4(1e20);
vec4 gComplexGraphCacheNormal = vec4(0.0,1.0,0.0,0.0);
float gComplexGraphCacheDistance = 1e20;
ComplexDual gComplexGraphCacheFunction;
ComplexDual cd_const(float a) { return ComplexDual(vec2(a, 0.0), vec2(0.0), vec2(0.0)); }
ComplexDual cd_make(vec2 v, vec2 dx, vec2 dy) { return ComplexDual(v, dx, dy); }
vec2 cdiv2(vec2 a, vec2 b)
{
    float d = max(dot(b, b), 1e-20);
    return vec2(a.x*b.x + a.y*b.y, a.y*b.x - a.x*b.y) / d;
}
ComplexDual cd_add(ComplexDual a, ComplexDual b) { return cd_make(a.value+b.value, a.dx+b.dx, a.dy+b.dy); }
ComplexDual cd_sub(ComplexDual a, ComplexDual b) { return cd_make(a.value-b.value, a.dx-b.dx, a.dy-b.dy); }
ComplexDual cd_neg(ComplexDual a) { return cd_make(-a.value, -a.dx, -a.dy); }
ComplexDual cd_mul(ComplexDual a, ComplexDual b)
{
    return cd_make(cmul(a.value,b.value), cmul(a.dx,b.value)+cmul(a.value,b.dx), cmul(a.dy,b.value)+cmul(a.value,b.dy));
}
ComplexDual cd_div(ComplexDual a, ComplexDual b)
{
    vec2 den = cmul(b.value,b.value);
    return cd_make(cdiv2(a.value,b.value), cdiv2(a.dx*b.value-a.value*b.dx,den), cdiv2(a.dy*b.value-a.value*b.dy,den));
}
ComplexDual cd_exp(ComplexDual a)
{
    vec2 v = exp(a.value.x) * vec2(cos(a.value.y), sin(a.value.y));
    return cd_make(v, cmul(v,a.dx), cmul(v,a.dy));
}
ComplexDual cd_log(ComplexDual a)
{
    vec2 v = vec2(log(max(length(a.value),1e-12)), atan(a.value.y,a.value.x));
    return cd_make(v, cdiv2(a.dx,a.value), cdiv2(a.dy,a.value));
}
ComplexDual cd_sin(ComplexDual a)
{
    vec2 v = vec2(sin(a.value.x)*cosh(a.value.y), cos(a.value.x)*sinh(a.value.y));
    vec2 derivative = vec2(cos(a.value.x)*cosh(a.value.y), -sin(a.value.x)*sinh(a.value.y));
    return cd_make(v, cmul(derivative,a.dx), cmul(derivative,a.dy));
}
ComplexDual cd_cos(ComplexDual a)
{
    vec2 v = vec2(cos(a.value.x)*cosh(a.value.y), -sin(a.value.x)*sinh(a.value.y));
    vec2 derivative = -vec2(sin(a.value.x)*cosh(a.value.y), cos(a.value.x)*sinh(a.value.y));
    return cd_make(v, cmul(derivative,a.dx), cmul(derivative,a.dy));
}
ComplexDual cd_tan(ComplexDual a) { return cd_div(cd_sin(a),cd_cos(a)); }
ComplexDual cd_sqrt(ComplexDual a)
{
    float magnitude = sqrt(max(length(a.value),0.0));
    float angle = 0.5 * atan(a.value.y,a.value.x);
    vec2 v = magnitude * vec2(cos(angle),sin(angle));
    vec2 denominator = 2.0 * v;
    return cd_make(v,cdiv2(a.dx,denominator),cdiv2(a.dy,denominator));
}
ComplexDual cd_arg(ComplexDual a)
{
    float d = max(dot(a.value,a.value),1e-20);
    float dx = (a.value.x*a.dx.y-a.value.y*a.dx.x)/d;
    float dy = (a.value.x*a.dy.y-a.value.y*a.dy.x)/d;
    return cd_make(vec2(atan(a.value.y,a.value.x),0.0),vec2(dx,0.0),vec2(dy,0.0));
}
ComplexDual cd_pow(ComplexDual a, ComplexDual b) { return cd_exp(cd_mul(b,cd_log(a))); }

ComplexDual complexGraphFunction(vec2 z)
{
    ComplexDual zv = cd_make(z, vec2(1.0,0.0), vec2(0.0,1.0));
    ComplexDual xv = cd_make(vec2(z.x,0.0), vec2(1.0,0.0), vec2(0.0));
    ComplexDual yv = cd_make(vec2(z.y,0.0), vec2(0.0), vec2(1.0,0.0));
    return __COMPLEX_GRAPH_EXPRESSION_BODY__;
}

// The graph is a codimension-two surface in R4. Its local normal-plane
// distance is ||J^T (J J^T)^-1 residual||, where J is the 2x4 Jacobian of
// (output - f(input)). Subtracting a small tube radius makes a renderable
// three-dimensional tubular boundary in the existing 4D ray-marching scene.
float complexGraphDistance(vec4 p, out vec4 outwardNormal)
{
    if (gComplexGraphCacheValid != 0
        && dot(p-gComplexGraphCachePoint,p-gComplexGraphCachePoint) < 1e-10)
    {
        outwardNormal = gComplexGraphCacheNormal;
        return gComplexGraphCacheDistance;
    }
    ComplexDual f = complexGraphFunction(p.xy);
    vec2 residual = vec2(p.z-f.value.x, p.w-f.value.y);
    vec4 g0 = vec4(-f.dx.x,-f.dy.x,1.0,0.0);
    vec4 g1 = vec4(-f.dx.y,-f.dy.y,0.0,1.0);
    float a = dot(g0,g0), b = dot(g0,g1), c = dot(g1,g1);
    float determinant = max(a*c-b*b,1e-12);
    float alpha = (c*residual.x-b*residual.y)/determinant;
    float beta = (a*residual.y-b*residual.x)/determinant;
    vec4 correction = g0*alpha + g1*beta;
    float distanceToGraph = length(correction);
    outwardNormal = distanceToGraph > 1e-9 ? correction/distanceToGraph : normalize(g0+g1);
    float fieldDistance = distanceToGraph - 0.5*max(uGeometryThickness,0.002);
    gComplexGraphCacheValid = 1;
    gComplexGraphCachePoint = p;
    gComplexGraphCacheNormal = outwardNormal;
    gComplexGraphCacheDistance = fieldDistance;
    gComplexGraphCacheFunction = f;
    return fieldDistance;
}

vec3 scalarDistancePalette(float distanceValue);
vec3 complexGraphPalette(vec4 p)
{
    ComplexDual f;
    if (gComplexGraphCacheValid != 0
        && dot(p-gComplexGraphCachePoint,p-gComplexGraphCachePoint) < 1e-10)
        f = gComplexGraphCacheFunction;
    else
        f = complexGraphFunction(p.xy);
    float magnitude = length(f.value);
    float phase = atan(f.value.y,f.value.x);
    vec3 color;
    if (uPaletteStyle == 10) // Dedicated Complex phase/magnitude palette
    {
        vec3 hue = 0.5 + 0.5*cos(phase + vec3(0.0,2.0943951,4.1887902));
        float brightness = 0.48 + 0.52*(1.0-exp(-0.55*magnitude));
        float bands = 0.88 + 0.12*cos(5.0*log(1.0+magnitude));
        color = hue*brightness*bands;
    }
    else if (uPaletteStyle == 11 || uPaletteStyle == 8 || uPaletteStyle == 9)
        color = scalarDistancePalette(magnitude);
    else
    {
        float angular = 0.5 + 0.5*sin((4.0*atan(p.y,p.x)+3.0*phase)*uDetailScale);
        float radial = 0.5 + 0.5*sin(4.0*magnitude*uDetailScale);
        if (uPaletteStyle == 1)
            color = mix(vec3(0.015,0.035,0.22),vec3(0.10,0.95,1.0),angular)*(0.45+0.55*radial)
                  + vec3(0.78,0.05,1.0)*pow(radial,3.0)*0.60;
        else if (uPaletteStyle == 2)
            color = mix(vec3(0.07,0.002,0.0),vec3(1.0,0.13,0.005),angular)
                  + vec3(1.0,0.64,0.10)*pow(radial,2.0)*0.72;
        else if (uPaletteStyle == 3)
            color = mix(vec3(0.005,0.035,0.15),vec3(0.02,0.92,0.78),angular)
                  + vec3(0.23,0.44,1.0)*radial*0.48;
        else if (uPaletteStyle == 4)
            color = 0.5+0.5*cos((angular+radial)*6.2831853+vec3(0.0,2.0943951,4.1887902));
        else if (uPaletteStyle == 5)
            color = mix(vec3(0.012,0.032,0.15),vec3(0.66,0.92,1.0),smoothstep(0.02,0.92,angular*0.74+radial*0.26));
        else if (uPaletteStyle == 6)
        {
            float facet = pow(abs(cos(5.0*atan(p.y,p.x)+3.0*phase)),7.0);
            color = mix(vec3(0.008,0.025,0.11),vec3(0.06,0.42,0.78),radial)
                  + vec3(0.73,0.91,1.0)*facet*pow(radial,2.0)*0.42;
        }
        else
            color = mix(mix(vec3(0.12,0.55,1.0),vec3(0.95,0.18,0.65),angular),vec3(1.0,0.72,0.24),radial);
    }
    if (uComplexGraphInputLines != 0)
    {
        float gridScale = clamp(uComplexGraphLineDetail, 1.0, 30.0);
        vec2 cell = abs(fract(p.xy*gridScale + 0.5)-0.5)/gridScale;
        float lineDistance = min(cell.x, cell.y);
        float lineWidth = 0.012/gridScale;
        float aa = max(fwidth(lineDistance), 0.00035);
        float lineMask = 1.0-smoothstep(lineWidth, lineWidth+aa, lineDistance);
        // A subdued high-contrast line keeps the function's phase/magnitude
        // palette legible while exposing the underlying input C coordinates.
        color = mix(color, vec3(0.035,0.045,0.060), 0.78*lineMask);
    }
    return color;
}

vec3 applySceneAxisOverlay(vec4 p, vec3 baseColor)
{
    if (uSceneAxisDisplay == 0) return baseColor;
    vec3 axisColors[4] = vec3[4](vec3(1.0,0.24,0.22), vec3(0.28,1.0,0.34),
                                  vec3(0.28,0.58,1.0), vec3(1.0,0.78,0.22));
    float strength = 0.0;
    vec3 overlay = vec3(0.0);
    if (uSceneAxisDisplay == 1)
    {
        float width = 0.018;
        for (int axis=0; axis<4; ++axis)
        {
            // A coordinate-axis trace is the visible intersection of the
            // corresponding coordinate hyperplane with the rendered surface.
            // Literal 1D axes often miss a 2D function graph entirely.
            float d = abs(p[axis]);
            float mask = 1.0-smoothstep(width, width*2.2, d);
            float contribution = mask*(1.0-strength);
            overlay += axisColors[axis]*contribution;
            strength = max(strength, mask);
        }
        return mix(baseColor, overlay, clamp(strength,0.0,0.96));
    }
    // Each coordinate hyperplane is a 3D slice through the 4D scene. Their
    // low-opacity tint makes them readable without hiding the surface.
    for (int axis=0; axis<4; ++axis)
    {
        float d = abs(p[axis]);
        float mask = 1.0-smoothstep(0.018, 0.11, d);
        overlay += axisColors[axis]*mask;
        strength = max(strength, mask);
    }
    float alpha = min(0.48, 0.30*strength);
    return mix(baseColor, overlay/max(strength,1e-4), alpha);
}

float geometrySignedDistance(vec4 p)
{
    if (!pointIsKept(p)) return 1e6;
    if (uObjectMode == 6)
    {
        vec4 graphNormal;
        return complexGraphDistance(p, graphNormal);
    }
    if (uObjectMode == 1 || uObjectMode == 2 || uObjectMode == 3)
        return primitiveShellDistance(p, uObjectMode, uGeometryRadius, uGeometryRadius2, uGeometryThickness);
    if (uObjectMode == 5)
    {
        float closest = 1e6;
        for (int objectIndex = 0; objectIndex < 8; ++objectIndex)
        {
            if (objectIndex >= uSceneObjectCount) break;
            vec4 meta = uSceneObjectMeta[objectIndex];
            int objectType = int(meta.x + 0.5);
            vec4 localPoint = p - uSceneObjectPositions[objectIndex];
            // Outside a conservative bounding sphere, its distance is a lower
            // bound on the true shell distance. Skip expensive torus/box fields
            // when another object is already closer.
            float lowerBound = length(localPoint) - primitiveShellBoundRadius(objectType, meta.y, meta.z, meta.w);
            if (lowerBound > closest) continue;
            float objectDistance = primitiveShellDistance(localPoint, objectType, meta.y, meta.z, meta.w);
            closest = min(closest, objectDistance);
        }
        return closest;
    }
    // The Menger sponge is a discrete hierarchical solid. It is intersected by
    // exact cell traversal below, not by pretending it has a smooth SDF.
    return 1e6;
}

// Return the solid/void state and the largest base-3 cell that contains p.
// Generalized to four coordinates: at each level remove children with middle
// trits in at least two axes (the 4D analogue of the classical 3D rule).
bool mengerCellAt(vec4 p, out bool solid, out vec4 cellMin, out vec4 cellMax)
{
    if (!pointIsKept(p)) { solid = false; cellMin = vec4(-max(uGeometryRadius, 0.15)); cellMax = vec4(max(uGeometryRadius, 0.15)); return false; }
    float radius = max(uGeometryRadius, 0.15);
    if (any(lessThan(p, vec4(-radius))) || any(greaterThanEqual(p, vec4(radius))))
    {
        solid = false;
        cellMin = vec4(-radius);
        cellMax = vec4(radius);
        return false;
    }

    // Symmetric bounds keep the sponge's geometric centre exactly at (0,0,0,0).
    // The apparent central gap is intentional: the Menger rule removes middle-trit cells.
    cellMin = vec4(-radius);
    float cellSize = 2.0 * radius;
    solid = true;
    int depth = clamp(uMengerIterations, 1, 7);
    for (int level = 0; level < 7; ++level)
    {
        if (level >= depth) break;
        vec4 local = clamp((p - cellMin) / cellSize, vec4(0.0), vec4(0.999999));
        ivec4 digit = ivec4(floor(local * 3.0));
        digit = clamp(digit, ivec4(0), ivec4(2));
        int middleCount = (digit.x == 1 ? 1 : 0)
                        + (digit.y == 1 ? 1 : 0)
                        + (digit.z == 1 ? 1 : 0)
                        + (digit.w == 1 ? 1 : 0);
        cellSize /= 3.0;
        cellMin += vec4(digit) * cellSize;
        if (middleCount >= 2)
        {
            solid = false;
            cellMax = cellMin + vec4(cellSize);
            return true;
        }
    }
    cellMax = cellMin + vec4(cellSize);
    return true;
}

bool mengerIsSolid(vec4 p)
{
    bool solid;
    vec4 cellMin;
    vec4 cellMax;
    if (!mengerCellAt(p, solid, cellMin, cellMax)) return false;
    return solid;
}

bool intersectMengerBounds(vec4 rayOrigin, vec4 rayDirection,
                           out float tNear, out float tFar,
                           out vec4 normalNear, out vec4 normalFar)
{
    float radius = max(uGeometryRadius, 0.15);
    tNear = -1e20;
    tFar = 1e20;
    normalNear = vec4(0.0);
    normalFar = vec4(0.0);
    for (int axis = 0; axis < 4; ++axis)
    {
        float origin = rayOrigin[axis];
        float direction = rayDirection[axis];
        if (abs(direction) < 1e-8)
        {
            if (origin < -radius || origin > radius) return false;
            continue;
        }
        float ta = (-radius - origin) / direction;
        float tb = ( radius - origin) / direction;
        vec4 na = vec4(0.0); na[axis] = -1.0;
        vec4 nb = vec4(0.0); nb[axis] =  1.0;
        if (ta > tb)
        {
            float tempT = ta; ta = tb; tb = tempT;
            vec4 tempN = na; na = nb; nb = tempN;
        }
        if (ta > tNear) { tNear = ta; normalNear = na; }
        if (tb < tFar)  { tFar = tb; normalFar = nb; }
        if (tNear > tFar) return false;
    }
    return tFar >= max(tNear, 0.0);
}

void mengerCellExit(vec4 rayOrigin, vec4 rayDirection, float currentT,
                    vec4 cellMin, vec4 cellMax,
                    out float exitT, out vec4 exitNormal)
{
    exitT = 1e20;
    exitNormal = vec4(0.0);
    for (int axis = 0; axis < 4; ++axis)
    {
        float direction = rayDirection[axis];
        if (abs(direction) < 1e-8) continue;
        float boundary = direction > 0.0 ? cellMax[axis] : cellMin[axis];
        float candidate = (boundary - rayOrigin[axis]) / direction;
        if (candidate > currentT + 1e-7 && candidate < exitT)
        {
            exitT = candidate;
            exitNormal = vec4(0.0);
            exitNormal[axis] = direction > 0.0 ? 1.0 : -1.0;
        }
    }
}

// Hierarchical DDA through Menger cells. At each location it descends base-3
// levels only until it finds a removed cell, then jumps to that whole cell's
// exit. Retained leaves are traversed by exact 4D box-face intersections. This
// is much cheaper than tiny uniform SDF steps and avoids repeatedly evaluating
// the same cell while the ray remains inside it.
bool traceMengerBoundary(vec4 rayOrigin, vec4 rayDirection,
                         float startT, float maxT,
                         out float hitT, out vec4 hitNormal)
{
    if (!clipRayByDivider(rayOrigin, rayDirection, startT, maxT)) return false;
    float tNear, tFar;
    vec4 normalNear, normalFar;
    if (!intersectMengerBounds(rayOrigin, rayDirection, tNear, tFar, normalNear, normalFar)) return false;
    float currentT = max(startT, tNear);
    float endT = min(maxT, tFar);
    if (currentT > endT) return false;


    float leafSize = (2.0 * max(uGeometryRadius, 0.15)) / pow(3.0, float(clamp(uMengerIterations, 1, 7)));
    float epsilon = max(1e-6, leafSize * 0.001);
    vec4 samplePoint = rayOrigin + rayDirection * (currentT + epsilon);
    bool currentSolid;
    vec4 cellMin, cellMax;
    if (!mengerCellAt(samplePoint, currentSolid, cellMin, cellMax)) return false;

    // A solid cell touching the outer box is a real hit at the outer entry face.
    if (currentT <= tNear + epsilon && currentSolid)
    {
        hitT = tNear;
        hitNormal = normalNear;
        return true;
    }

    int depth = clamp(uMengerIterations, 1, 7);
    // A ray can cross at most roughly four grid planes per base-3 coordinate
    // axis. Give deep sponges enough DDA visits even when preview SDF steps are low.
    int depthTraversalBudget = int(4.0 * pow(3.0, float(depth)));
    int traversalBudget = min(9000, max(uMaxSteps, depthTraversalBudget));
    for (int cellStep = 0; cellStep < traversalBudget; ++cellStep)
    {
        if (currentT >= endT) break;
        float cellExitT;
        vec4 cellExitNormal;
        mengerCellExit(rayOrigin, rayDirection, currentT, cellMin, cellMax, cellExitT, cellExitNormal);
        if (cellExitT > 1e19) return false;
        if (cellExitT >= endT - epsilon)
        {
            if (currentSolid && endT >= tFar - epsilon)
            {
                hitT = tFar;
                hitNormal = normalFar;
                return true;
            }
            return false;
        }

        float nextT = cellExitT + epsilon;
        vec4 nextPoint = rayOrigin + rayDirection * nextT;
        bool nextSolid;
        vec4 nextMin, nextMax;
        if (!mengerCellAt(nextPoint, nextSolid, nextMin, nextMax))
        {
            if (currentSolid && cellExitT <= tFar + epsilon)
            {
                hitT = min(cellExitT, tFar);
                hitNormal = cellExitT >= tFar - epsilon ? normalFar : cellExitNormal;
                return true;
            }
            return false;
        }
        if (nextSolid != currentSolid)
        {
            hitT = cellExitT;
            hitNormal = currentSolid ? cellExitNormal : -cellExitNormal;
            return true;
        }
        currentT = nextT;
        currentSolid = nextSolid;
        cellMin = nextMin;
        cellMax = nextMax;
    }
    return false;
}


bool sceneContains(vec4 p, int iterationLimit)
{
    if (uObjectMode == 4) return mengerIsSolid(p);
    if (uObjectMode != 0) return geometrySignedDistance(p) < 0.0;
    return testFractalLimit(p, iterationLimit) == -1;
}


// Fast classifier for secondary glass rays. It performs two recurrence steps
// per escape test, halving branch/compare frequency. A returned non-negative
// result is a definite escape; -1 means "not escaped within this cap". The
// latter is only accepted as an interior hit after the higher capped verifier.
int testFractalLimitSparse(vec4 p, int iterationLimit)
{
    if (!pointIsKept(p)) return 0;
    int limit = max(iterationLimit, 1);
    int pairedLimit = limit - (limit % 2);

    if (uFractalType != 0)
    {
        vec4 q, c;
        initializeQuaternionOrbit(p, q, c);
        float thresholdSquared = escapeThresholdSquared(c);
        for (int i = 0; i < pairedLimit; i += 2)
        {
            q = quaternionSquare(q) + c;
            q = quaternionSquare(q) + c;
            float mag2 = dot(q, q);
            if (mag2 > thresholdSquared || any(isnan(q)) || any(isinf(q))) return i + 1;
        }
        if (pairedLimit < limit)
        {
            q = quaternionSquare(q) + c;
            float mag2 = dot(q, q);
            if (mag2 > thresholdSquared || any(isnan(q)) || any(isinf(q))) return pairedLimit;
        }
        return -1;
    }

    vec2 z = p.xy;
    vec2 c = p.zw + uParameterOffset;
    float thresholdSquared = escapeThresholdSquared(c);
    for (int i = 0; i < pairedLimit; i += 2)
    {
        z = cmul(z, z) + c;
        z = cmul(z, z) + c;
        float mag2 = dot(z, z);
        if (mag2 > thresholdSquared || any(isnan(z)) || any(isinf(z))) return i + 1;
    }
    if (pairedLimit < limit)
    {
        z = cmul(z, z) + c;
        float mag2 = dot(z, z);
        if (mag2 > thresholdSquared || any(isnan(z)) || any(isinf(z))) return pairedLimit;
    }
    return -1;
}

// A continuous orbit-magnitude palette signal. Escaped orbits use the
// standard smooth-iteration correction; bounded surface points use a stable
// log-magnitude average so their absolute value still drives color variation.
float smoothOrbitValue(vec4 p)
{
    if (fractalOrbitCacheMatches(p) && gFractalOrbitCacheHasSmooth != 0)
        return gFractalOrbitCacheSmooth;

    float smoothValue;
    vec4 unusedNormal;
    bool normalValid;
    analyzeFractalOrbitData(p, false, true,
                            smoothValue, unusedNormal, normalValid);
    // Keep the result available if another shading branch asks for it again.
    gFractalOrbitCachePoint = p;
    gFractalOrbitCacheSmooth = smoothValue;
    gFractalOrbitCacheHasSmooth = 1;
    gFractalOrbitCacheHasNormal = 0;
    gFractalOrbitCacheValid = 1;
    return smoothValue;
}

// Compact escape-time palette for the unlit Ghost overlay. This is evaluated
// once per ray after the march, rather than invoking trig functions per step.
vec3 ghostEscapePalette(float normalizedIteration)
{
    float x = fract(normalizedIteration * 0.82);
    if (uGhostPaletteStyle == 1) // Fire
        return mix(vec3(0.10, 0.005, 0.0), vec3(1.0, 0.18, 0.015), smoothstep(0.05, 0.60, x))
             + vec3(1.0, 0.55, 0.12) * pow(x, 5.0) * 0.35;
    if (uGhostPaletteStyle == 2) // Ocean
        return mix(vec3(0.0, 0.025, 0.16), vec3(0.0, 0.85, 0.95), smoothstep(0.0, 0.8, x));
    if (uGhostPaletteStyle == 3) // Aurora
        return mix(vec3(0.03, 0.06, 0.18), vec3(0.24, 1.0, 0.56), 0.5 + 0.5 * sin(x * 6.2831853 + 0.8));
    if (uGhostPaletteStyle == 4) // Monochrome
        return vec3(0.20 + 0.80 * x) * mix(vec3(1.0), uMonoColor, 0.25);
    if (uGhostPaletteStyle == 5) // Ice: blue-white layered gradients
        return mix(vec3(0.015, 0.035, 0.15), vec3(0.32, 0.82, 1.0), smoothstep(0.0, 0.72, x))
             + vec3(0.70, 0.92, 1.0) * pow(x, 5.0) * 0.55;
    float phase = normalizedIteration * 18.84955592;
    vec3 hue = 0.5 + 0.5 * cos(phase + vec3(0.0, 2.09439510, 4.18879020));
    return mix(hue, uMonoColor, 0.18);
}

vec3 scalarDistancePalette(float distanceValue)
{
    // Log compression keeps near and far regions both legible. Detail scale
    // controls band frequency, not ray-march precision.
    float phase = log(1.0 + max(distanceValue, 0.0)) * (2.4 + 2.0 * uDetailScale);
    return 0.5 + 0.5 * cos(phase + vec3(0.0, 2.0943951, 4.1887902));
}

vec3 artisticFractalPalette(float zAngle, float cAngle, float cRadius, float orbitValue)
{
    float angular = 0.5 + 0.5 * sin((4.0 * zAngle + 3.0 * cAngle) * uDetailScale);
    float radial = 0.5 + 0.5 * sin(4.0 * cRadius * uDetailScale);
    if (uPaletteStyle == 1) // Electric
        return mix(vec3(0.015, 0.035, 0.22), vec3(0.10, 0.95, 1.0), angular) * (0.45 + 0.55 * radial)
             + vec3(0.78, 0.05, 1.0) * pow(radial, 3.0) * 0.60;
    if (uPaletteStyle == 2) // Fire
        return mix(vec3(0.07, 0.002, 0.0), vec3(1.0, 0.13, 0.005), angular)
             + vec3(1.0, 0.64, 0.10) * pow(radial, 2.0) * 0.72;
    if (uPaletteStyle == 3) // Ocean
        return mix(vec3(0.005, 0.035, 0.15), vec3(0.02, 0.92, 0.78), angular)
             + vec3(0.23, 0.44, 1.0) * radial * 0.48;
    if (uPaletteStyle == 4) // Prismatic
    {
        float phase = (angular + radial) * 6.2831853 + orbitValue * 0.22;
        return 0.5 + 0.5 * cos(phase + vec3(0.0, 2.0943951, 4.1887902));
    }
    if (uPaletteStyle == 5) // Ice: glacial blue with luminous cyan edges
    {
        vec3 deepIce = vec3(0.012, 0.032, 0.15);
        vec3 blueIce = vec3(0.055, 0.34, 0.78);
        vec3 frost = vec3(0.66, 0.92, 1.0);
        float band = smoothstep(0.02, 0.92, angular * 0.74 + radial * 0.26);
        float glint = pow(max(0.0, cos((angular * 5.0 + radial * 3.0 + orbitValue * 0.11) * 6.2831853)), 8.0);
        return mix(mix(deepIce, blueIce, band), frost, 0.32 * pow(radial, 3.0))
             + vec3(0.52, 0.82, 1.0) * glint * 0.35;
    }
    if (uPaletteStyle == 6) // Icebox Crystal: angular, faceted, high-contrast icy bands
    {
        float facet = pow(abs(cos(5.0 * zAngle + 3.0 * cAngle)), 7.0);
        float layers = 0.5 + 0.5 * cos((angular * 3.0 + radial * 2.0 + orbitValue * 0.04) * 6.2831853);
        vec3 crystal = mix(vec3(0.008, 0.025, 0.11), vec3(0.06, 0.42, 0.78), smoothstep(0.08, 0.90, layers));
        crystal = mix(crystal, vec3(0.36, 0.83, 0.99), 0.40 * radial);
        return crystal + vec3(0.73, 0.91, 1.0) * facet * pow(radial, 2.0) * 0.42;
    }
    vec3 a = vec3(0.12, 0.55, 1.0);
    vec3 b = vec3(0.95, 0.18, 0.65);
    vec3 c = vec3(1.0, 0.72, 0.24);
    return mix(mix(a, b, angular), c, radial);
}

float insideSet(vec4 p)
{
    if (uObjectMode == 4) return mengerIsSolid(p) ? 1.0 : 0.0;
    if (uObjectMode != 0)
        return geometrySignedDistance(p) < 0.0 ? 1.0 : 0.0;
    // Normal estimation trades some sub-pixel precision for much less shader
    // work. Primary ray-march classification still uses the full iteration cap.
    return testFractalLimit(p, min(uMaxIteration, uShadingIterationLimit)) == -1
        ? 1.0 : 0.0;
}


// ------------------------------------------------------------
// Estimate the boundary normal in four dimensions
// ------------------------------------------------------------

// Geometry normals are analytic and avoid eight full SDF evaluations.
vec4 geometrySurfaceNormalOutward(vec4 p);

vec4 estimateNormal(vec4 p)
{
    float e = uNormalEpsilon;

    if (uObjectMode == 1 || uObjectMode == 2 || uObjectMode == 3 || uObjectMode == 5 || uObjectMode == 6)
        return -geometrySurfaceNormalOutward(p); // preserve the inward-normal convention

    if (uObjectMode == 4)
        return vec4(0.0, -1.0, 0.0, 0.0); // Menger hits carry an exact cell-face normal.

    if (uObjectMode == 0)
    {
        if (fractalOrbitCacheMatches(p) && gFractalOrbitCacheHasNormal != 0)
            return gFractalOrbitCacheNormal;
        float unusedSmooth;
        vec4 orbitNormal;
        bool orbitNormalValid;
        analyzeFractalOrbitData(p, true, false,
                                unusedSmooth, orbitNormal, orbitNormalValid);
        if (orbitNormalValid)
        {
            gFractalOrbitCachePoint = p;
            gFractalOrbitCacheNormal = orbitNormal;
            gFractalOrbitCacheHasNormal = 1;
            gFractalOrbitCacheHasSmooth = 0;
            gFractalOrbitCacheValid = 1;
            return orbitNormal;
        }
    }

    vec4 dx = vec4(e, 0.0, 0.0, 0.0);
    vec4 dy = vec4(0.0, e, 0.0, 0.0);
    vec4 dz = vec4(0.0, 0.0, e, 0.0);
    vec4 dw = vec4(0.0, 0.0, 0.0, e);

    vec4 n = vec4(
        insideSet(p + dx) - insideSet(p - dx),
        insideSet(p + dy) - insideSet(p - dy),
        insideSet(p + dz) - insideSet(p - dz),
        insideSet(p + dw) - insideSet(p - dw)
    );

    float n2 = dot(n, n);

    if (n2 < 1e-8)
        return vec4(0.0, 1.0, 0.0, 0.0);

    return n * inversesqrt(n2);
}


float insideSetSparse(vec4 p, int iterationLimit)
{
    if (uObjectMode != 0)
        return geometrySignedDistance(p) < 0.0 ? 1.0 : 0.0;
    return testFractalLimitSparse(p, iterationLimit) == -1 ? 1.0 : 0.0;
}

// Secondary glass rays need an exit normal, but spending the full normal/shadow
// iteration budget eight times per pixel is costly. Use a bounded sparse test;
// the user can trade normal fidelity for speed through the glass iteration cap.
vec4 estimateGlassNormal(vec4 p)
{
    if (uObjectMode != 0)
        return estimateNormal(p);
    if (fractalOrbitCacheMatches(p) && gFractalOrbitCacheHasNormal != 0)
        return gFractalOrbitCacheNormal;
    float unusedSmooth;
    vec4 orbitNormal;
    bool orbitNormalValid;
    analyzeFractalOrbitData(p, true, false,
                            unusedSmooth, orbitNormal, orbitNormalValid);
    if (orbitNormalValid)
    {
        gFractalOrbitCachePoint = p;
        gFractalOrbitCacheNormal = orbitNormal;
        gFractalOrbitCacheHasNormal = 1;
        gFractalOrbitCacheHasSmooth = 0;
        gFractalOrbitCacheValid = 1;
        return orbitNormal;
    }
    float e = uNormalEpsilon;
    int normalLimit = min(uShadingIterationLimit, max(64, uGlassIterationCap * 2));
    vec4 dx = vec4(e, 0.0, 0.0, 0.0);
    vec4 dy = vec4(0.0, e, 0.0, 0.0);
    vec4 dz = vec4(0.0, 0.0, e, 0.0);
    vec4 dw = vec4(0.0, 0.0, 0.0, e);
    vec4 n = vec4(
        insideSetSparse(p + dx, normalLimit) - insideSetSparse(p - dx, normalLimit),
        insideSetSparse(p + dy, normalLimit) - insideSetSparse(p - dy, normalLimit),
        insideSetSparse(p + dz, normalLimit) - insideSetSparse(p - dz, normalLimit),
        insideSetSparse(p + dw, normalLimit) - insideSetSparse(p - dw, normalLimit)
    );
    float n2 = dot(n, n);
    if (n2 < 1e-8)
        return vec4(0.0, 1.0, 0.0, 0.0);
    return n * inversesqrt(n2);
}


// ------------------------------------------------------------
// Approximate hard shadows
// ------------------------------------------------------------

float shadowVisibility(vec4 p, vec4 normal)
{
    vec4 toLight = uLightPosition - p;
    float lightDistance = length(toLight);

    if (lightDistance < 1e-5)
        return 1.0;

    vec4 lightDir = toLight / lightDistance;
    vec4 origin = p + normal * uShadowBias;
    if (!pointIsKept(p) || (uDividerEnabled != 0 && dividerSignedDistance(uLightPosition) < 0.0))
        return 0.20;
    float dividerStart = 0.0;
    float dividerEnd = max(lightDistance - uShadowBias, 0.0);
    if (!clipRayByDivider(origin, lightDir, dividerStart, dividerEnd)) return 1.0;
    origin += lightDir * dividerStart;
    lightDistance = max(0.0, dividerEnd - dividerStart);
    float observerT = intersectUserSphere(origin, lightDir);
    if (observerT >= 0.0 && observerT < lightDistance) return 0.20;

    if (uObjectMode == 4)
    {
        float shadowHitT;
        vec4 shadowHitNormal;
        if (traceMengerBoundary(origin, lightDir, 0.0, lightDistance - uShadowBias, shadowHitT, shadowHitNormal))
            return 0.20;
        return 1.0;
    }

    if (uObjectMode != 0)
    {
        // Distance-field shadow marching detects thin shells without spending
        // the full fractal classifier budget at each evenly spaced sample.
        float shadowTravel = 0.0;
        int geometryShadowSteps = min(uShadowSteps, 192);
        for (int i = 0; i < 192; ++i)
        {
            if (i >= geometryShadowSteps || shadowTravel >= lightDistance - uShadowBias)
                break;
            vec4 q = origin + lightDir * shadowTravel;
            float shadowDistance = geometrySignedDistance(q);
            if (shadowDistance <= 0.002)
                return 0.20;
            shadowTravel += clamp(shadowDistance * 0.80, 0.003, 0.25);
        }
        return 1.0;
    }

    // Shadows are a quality approximation: cap each orbit test at 96 iterations
    // even when primary intersections use hundreds or thousands of iterations.
    // Lower user shading limits still apply.
    int shadowIterationLimit = min(uMaxIteration, min(uShadingIterationLimit, 96));
    int shadowStepCount = (uDistanceEstimationEnabled != 0)
        ? min(max(uShadowSteps, 64), 192) : max(uShadowSteps, 1);
    float baseStep = lightDistance / float(shadowStepCount);
    float shadowTravel = baseStep;

    // Adaptive shadow marching: low escape counts usually mark points well away
    // from this escape-time boundary, so advance farther there. Late escapes keep
    // the configured base step. This is a heuristic rather than a certified DE.
    for (int i = 0; i < shadowStepCount; ++i)
    {
        if (shadowTravel >= lightDistance - uShadowBias)
            break;

        vec4 q = origin + lightDir * shadowTravel;
        float estimatedShadowDistance = 0.0;
        int shadowEscape = (uDistanceEstimationEnabled != 0)
            ? testFractalWithDistance(q, shadowIterationLimit, estimatedShadowDistance)
            : testFractalLimit(q, shadowIterationLimit);
        if (shadowEscape == -1)
            return 0.20;

        float proximityStep = min(0.12, 3.0 / (float(shadowEscape) + 75.0));
        if (uDistanceEstimationEnabled != 0
            && estimatedShadowDistance >= 0.0
            && !isnan(estimatedShadowDistance) && !isinf(estimatedShadowDistance))
        {
            // Treat a very small positive estimate as a conservative shadow hit.
            // Otherwise advance by a fraction of the estimated empty-space gap;
            // unlike fixed-step marching, this adapts to both broad and thin detail.
            if (estimatedShadowDistance <= max(0.001, 0.5 * uShadowBias))
                return 0.20;
            float deStep = clamp(estimatedShadowDistance * 0.35, 0.00025, 0.25);
            shadowTravel += min(deStep, lightDistance - shadowTravel);
        }
        else
        {
            shadowTravel += max(baseStep, proximityStep);
        }
    }

    return 1.0;
}


// ------------------------------------------------------------
// Background and light glow
// ------------------------------------------------------------

vec3 backgroundColor(vec2 screen)
{
    float gradient = 0.5 + 0.5 * screen.y;

    return vec3(
        0.008 + 0.012 * gradient,
        0.012 + 0.016 * gradient,
        0.028 + 0.035 * gradient
    );
}


// Simple studio environment used by reflections and by the far-side glass ray.
// Roughness broadens the softbox rather than tracing many stochastic rays.
vec3 sampleStudioEnvironment(vec4 worldDirection, float roughness)
{
    vec4 localDirection = normalize(transpose(uRotation) * worldDirection);
    float h = localDirection.y;
    float skyAmount = smoothstep(-0.42, 0.72, h);
    vec3 env = mix(vec3(0.010, 0.014, 0.025), vec3(0.30, 0.37, 0.50), skyAmount);
    float r = clamp(roughness, 0.0, 1.0);
    float boxWidth = mix(7.0, 1.6, r);
    float softbox = exp(-pow((h - 0.48) * boxWidth, 2.0));
    float sideStrip = exp(-pow((localDirection.x + 0.42) * mix(13.0, 3.0, r), 2.0))
                    * exp(-pow((h - 0.02) * mix(4.0, 1.8, r), 2.0));
    env += vec3(0.76, 0.84, 0.98) * softbox * mix(0.92, 0.36, r);
    env += vec3(0.22, 0.27, 0.36) * sideStrip;
    return env;
}

int closestSceneObjectIndex(vec4 p)
{
    float closest = 1e20;
    int selected = -1;
    for (int i = 0; i < 8; ++i)
    {
        if (i >= uSceneObjectCount) break;
        vec4 meta = uSceneObjectMeta[i];
        int objectType = int(meta.x + 0.5);
        vec4 localPoint = p - uSceneObjectPositions[i];
        float lowerBound = length(localPoint) - primitiveShellBoundRadius(objectType, meta.y, meta.z, meta.w);
        if (lowerBound > closest) continue;
        float d = primitiveShellDistance(localPoint, objectType, meta.y, meta.z, meta.w);
        if (d < closest) { closest = d; selected = i; }
    }
    return selected;
}

vec4 primitiveShellNormalOutward(vec4 p, int objectType, float radius, float radius2)
{
    float r1 = max(radius, 0.05);
    if (objectType == 1)
    {
        float radial = max(length(p), 1e-8);
        return normalize(p) * (radial >= r1 ? 1.0 : -1.0);
    }
    if (objectType == 2)
    {
        vec4 q = abs(p) - vec4(r1);
        float outsideDistance = length(max(q, vec4(0.0)));
        float signedSurface = outsideDistance + min(max(max(q.x, q.y), max(q.z, q.w)), 0.0);
        vec4 gradient;
        if (outsideDistance > 1e-7)
        {
            gradient = normalize(max(q, vec4(0.0)) * sign(p));
        }
        else
        {
            int axis = 0;
            float largest = q.x;
            if (q.y > largest) { axis = 1; largest = q.y; }
            if (q.z > largest) { axis = 2; largest = q.z; }
            if (q.w > largest) { axis = 3; }
            gradient = vec4(0.0);
            gradient[axis] = p[axis] >= 0.0 ? 1.0 : -1.0;
        }
        return gradient * (signedSurface >= 0.0 ? 1.0 : -1.0);
    }
    float rhoA = max(length(p.xy), 1e-8);
    float rhoB = max(length(p.zw), 1e-8);
    vec2 radialOffset = vec2(rhoA - r1, rhoB - max(radius2, 0.05));
    float radialLength = max(length(radialOffset), 1e-8);
    vec2 g = radialOffset / radialLength;
    return normalize(vec4(g.x * p.xy / rhoA, g.y * p.zw / rhoB));
}

vec4 geometrySurfaceNormalOutward(vec4 p)
{
    if (uObjectMode == 6)
    {
        vec4 graphNormal;
        complexGraphDistance(p, graphNormal);
        return graphNormal;
    }
    if (uObjectMode >= 1 && uObjectMode <= 3)
        return primitiveShellNormalOutward(p, uObjectMode, uGeometryRadius, uGeometryRadius2);
    if (uObjectMode == 5)
    {
        int selected = closestSceneObjectIndex(p);
        if (selected >= 0)
        {
            vec4 meta = uSceneObjectMeta[selected];
            return primitiveShellNormalOutward(p - uSceneObjectPositions[selected],
                int(meta.x + 0.5), meta.y, meta.z);
        }
    }
    return vec4(0.0, 1.0, 0.0, 0.0);
}

// Use the exact object returned by traceSimpleSceneRay. Re-querying the closest
// object at a boundary point can select a neighboring/overlapping object and
// produce a normal that sends the reflected ray in the wrong direction.
vec4 sceneObjectSurfaceNormalOutward(vec4 point, int objectIndex)
{
    int index = clamp(objectIndex, 0, 7);
    vec4 meta = uSceneObjectMeta[index];
    return normalize(primitiveShellNormalOutward(
        point - uSceneObjectPositions[index], int(meta.x + 0.5), meta.y, meta.z));
}

vec3 sceneObjectTint(int objectIndex)
{
    return uSceneObjectTintStrength[clamp(objectIndex, 0, 7)].rgb;
}

int sceneObjectMaterialMode(int objectIndex)
{
    int storedMode = int(round(uSceneObjectMaterial[clamp(objectIndex, 0, 7)].x));
    return storedMode < 0 ? uMaterialMode : storedMode;
}

float sceneObjectRoughness(int objectIndex)
{
    vec4 material = uSceneObjectMaterial[clamp(objectIndex, 0, 7)];
    return material.x < -0.5 ? uMaterialRoughness : clamp(material.y, 0.0, 1.0);
}

float sceneObjectIor(int objectIndex)
{
    vec4 material = uSceneObjectMaterial[clamp(objectIndex, 0, 7)];
    return material.x < -0.5 ? uMaterialIor : max(material.z, 1.001);
}

float sceneObjectTransmission(int objectIndex)
{
    vec4 material = uSceneObjectMaterial[clamp(objectIndex, 0, 7)];
    return material.x < -0.5 ? uMaterialTransmission : clamp(material.w, 0.0, 1.0);
}

float sceneObjectReflectionStrength(int objectIndex)
{
    int storedMode = int(round(uSceneObjectMaterial[clamp(objectIndex, 0, 7)].x));
    return storedMode < 0 ? uMetallicReflectionStrength : clamp(uSceneObjectTintStrength[clamp(objectIndex, 0, 7)].w, 0.0, 3.0);
}

// Analytic ray candidates for sphere and hypercube shells. Each object's
// intersection is solved independently, so a scene ray no longer re-evaluates
// the union SDF for every ray-march sample. Clifford tori use a short bounded
// SDF march only inside their conservative bounding sphere.
bool addSphereBoundaryCandidates(vec4 origin, vec4 direction, float radius,
                                 float maxTravel, inout float bestTravel)
{
    if (radius <= 1e-5) return false;
    float b = dot(origin, direction);
    float c = dot(origin, origin) - radius * radius;
    float discriminant = b * b - c;
    if (discriminant < 0.0) return false;
    float root = sqrt(max(discriminant, 0.0));
    float t0 = -b - root;
    float t1 = -b + root;
    bool found = false;
    if (t0 > 0.0025 && t0 < bestTravel && t0 <= maxTravel) { bestTravel = t0; found = true; }
    if (t1 > 0.0025 && t1 < bestTravel && t1 <= maxTravel) { bestTravel = t1; found = true; }
    return found;
}

bool addBoxBoundaryCandidates(vec4 origin, vec4 direction, float halfWidth,
                              float maxTravel, inout float bestTravel)
{
    if (halfWidth <= 1e-5) return false;
    float tNear = -1e20;
    float tFar = 1e20;
    for (int axis = 0; axis < 4; ++axis)
    {
        if (abs(direction[axis]) < 1e-8)
        {
            if (origin[axis] < -halfWidth || origin[axis] > halfWidth) return false;
        }
        else
        {
            float a = (-halfWidth - origin[axis]) / direction[axis];
            float b = ( halfWidth - origin[axis]) / direction[axis];
            float lo = min(a, b);
            float hi = max(a, b);
            tNear = max(tNear, lo);
            tFar = min(tFar, hi);
            if (tNear > tFar) return false;
        }
    }
    if (tFar <= 0.0025) return false;
    bool found = false;
    if (tNear > 0.0025 && tNear < bestTravel && tNear <= maxTravel) { bestTravel = tNear; found = true; }
    if (tFar > 0.0025 && tFar < bestTravel && tFar <= maxTravel) { bestTravel = tFar; found = true; }
    return found;
}

bool traceOneScenePrimitive(vec4 worldOrigin, vec4 direction, vec4 objectPosition,
                            vec4 meta, float maxTravel, int maxSteps,
                            out float candidateTravel)
{
    int objectType = int(meta.x + 0.5);
    float radius = max(meta.y, 0.05);
    float radius2 = max(meta.z, 0.05);
    float halfThickness = 0.5 * max(meta.w, 0.002);
    vec4 localOrigin = worldOrigin - objectPosition;
    float best = maxTravel + 1.0;
    bool found = false;
    if (objectType == 1)
    {
        found = addSphereBoundaryCandidates(localOrigin, direction, radius + halfThickness, maxTravel, best);
        if (radius - halfThickness > 0.001)
            found = addSphereBoundaryCandidates(localOrigin, direction, radius - halfThickness, maxTravel, best) || found;
    }
    else if (objectType == 2)
    {
        found = addBoxBoundaryCandidates(localOrigin, direction, radius + halfThickness, maxTravel, best);
        if (radius - halfThickness > 0.001)
            found = addBoxBoundaryCandidates(localOrigin, direction, radius - halfThickness, maxTravel, best) || found;
    }
    else if (objectType == 3)
    {
        float boundRadius = length(vec2(radius + halfThickness, radius2 + halfThickness));
        float b = dot(localOrigin, direction);
        float c = dot(localOrigin, localOrigin) - boundRadius * boundRadius;
        float disc = b * b - c;
        if (disc < 0.0) return false;
        float root = sqrt(max(disc, 0.0));
        float beginT = max(-b - root, 0.0);
        float endT = min(-b + root, maxTravel);
        if (endT <= beginT) return false;
        float t = beginT + 0.001;
        float previous = primitiveShellDistance(localOrigin + direction * t, 3, radius, radius2, meta.w);
        int limit = clamp(maxSteps, 4, 12);
        for (int i = 0; i < limit; ++i)
        {
            if (t >= endT) break;
            if (abs(previous) <= 0.0025)
            {
                best = t;
                found = true;
                break;
            }
            float dt = clamp(abs(previous) * 0.82, 0.0015, 0.12);
            float nextT = min(t + dt, endT);
            float nextD = primitiveShellDistance(localOrigin + direction * nextT, 3, radius, radius2, meta.w);
            if (previous * nextD <= 0.0 || abs(nextD) <= 0.0025)
            {
                float lo = t;
                float hi = nextT;
                for (int refine = 0; refine < 5; ++refine)
                {
                    float mid = 0.5 * (lo + hi);
                    float md = primitiveShellDistance(localOrigin + direction * mid, 3, radius, radius2, meta.w);
                    if ((previous <= 0.0 && md <= 0.0) || (previous >= 0.0 && md >= 0.0)) lo = mid;
                    else hi = mid;
                }
                best = 0.5 * (lo + hi);
                found = true;
                break;
            }
            t = nextT;
            previous = nextD;
        }
    }
    if (found && best > 0.0025 && best <= maxTravel)
    {
        candidateTravel = best;
        return true;
    }
    return false;
}

bool traceSimpleSceneRay(vec4 rayOrigin, vec4 rayDirection, float maxTravel, int maxSteps,
                         out float hitTravel, out vec4 hitPoint, out int hitObject)
{
    float clippedStart = 0.0;
    float clippedEnd = maxTravel;
    if (!clipRayByDivider(rayOrigin, rayDirection, clippedStart, clippedEnd)) return false;
    vec4 clippedOrigin = rayOrigin + rayDirection * clippedStart;
    float clippedLength = max(0.0, clippedEnd - clippedStart);
    float closest = clippedLength + 1.0;
    int selected = -1;
    for (int objectIndex = 0; objectIndex < 8; ++objectIndex)
    {
        if (objectIndex >= uSceneObjectCount) break;
        float candidate;
        if (traceOneScenePrimitive(clippedOrigin, rayDirection,
                                   uSceneObjectPositions[objectIndex],
                                   uSceneObjectMeta[objectIndex], clippedLength, maxSteps, candidate)
            && candidate < closest)
        {
            closest = candidate;
            selected = objectIndex;
        }
    }
    if (selected < 0) return false;
    hitTravel = clippedStart + closest;
    hitPoint = rayOrigin + rayDirection * hitTravel;
    hitObject = selected;
    return true;
}

// This helper is defined in the optical-path section below, but is used here
// for bounded mirror-floor scene rays.
float currentClipRadius();

// Floor intersections are independent of the object's clipping sphere. A camera
// below the floor, or a ray travelling upward/parallel to it, never sees it.
float floorIntersectionT(vec4 rayOrigin, vec4 rayDirection)
{
    if (uFloorEnabled == 0 || rayOrigin.y <= uFloorHeight + 1e-4 || rayDirection.y >= -1e-7)
        return -1.0;
    float t = (uFloorHeight - rayOrigin.y) / rayDirection.y;
    if (t <= 0.0025) return -1.0;
    if (!pointIsKept(rayOrigin + rayDirection * t)) return -1.0;
    return t;
}

// FRACTAL_FLOOR_REFLECTION_HELPER_BEGIN
vec3 shadeFloorDiffuseBase(vec4 point);
float intersectLightSphere(vec4 rayOrigin, vec4 rayDirection);
vec3 shadeLightSphere(vec4 spherePoint);
// Trace a floor-reflection ray back into the fractal. Only called for a
// reflective floor in Fractal mode. The bounding sphere rejects rays that
// cannot reach the fractal; a capped orbit test handles most marching samples,
// and the full iteration count verifies only candidate hit samples.
vec3 fractalAlbedoAt(vec4 p)
{
    float radialDetail = 0.88 + 0.12 * cos(12.0 * length(p.xy) * uDetailScale);
    vec3 color;
    if (uColorMode == 1)
    {
        if (uSmoothEscapeColoring != 0)
        {
            float orbitValue = smoothOrbitValue(p);
            float smoothBand = 0.5 + 0.5 * sin(orbitValue * uSmoothColorScale * 2.0);
            color = uMonoColor * smoothBand;
        }
        else
        {
            float cRadius = length(p.zw);
            float band = 0.5 + 0.5 * sin(4.0 * cRadius * uDetailScale);
            color = uMonoColor * (0.92 + 0.08 * band);
        }
    }
    else
    {
        float zAngle = atan(p.y, p.x);
        float cAngle = atan(p.w, p.z);
        float cRadius = length(p.zw);
        float orbitForPalette = (uSmoothEscapeColoring != 0) ? smoothOrbitValue(p) : 0.0;
        color = artisticFractalPalette(zAngle, cAngle, cRadius, orbitForPalette);
        if (uSmoothEscapeColoring != 0 && uColorMode != 2)
        {
            float orbitValue = smoothOrbitValue(p);
            float smoothBand = 0.5 + 0.5 * sin(orbitValue * uSmoothColorScale * 2.0);
            vec3 smoothPalette = mix(vec3(0.04, 0.08, 0.22), vec3(0.98, 0.40, 0.12), smoothBand);
            smoothPalette = mix(smoothPalette, vec3(0.18, 0.85, 0.95),
                0.5 + 0.5 * sin(orbitValue * uSmoothColorScale * 0.63 + 1.2));
            color = mix(color, smoothPalette, 0.78);
        }
    }
    return color * radialDetail;
}

bool traceFractalForFloorReflection(vec4 rayOrigin, vec4 rayDirection,
                                    float maxTravel, out vec3 reflectedSurfaceColor)
{
    reflectedSurfaceColor = vec3(0.0);
    vec4 origin = rayOrigin;
    vec4 direction = normalize(rayDirection);
    vec3 radiance = vec3(0.0);
    float throughput = 1.0;
    float roughness = clamp(uMaterialRoughness, 0.0, 1.0);
    int bounceLimit = (uMultiBounceEnabled != 0)
        ? clamp(uMaxOpticalBounces, 1, 16) : 1;

    // The bounded for-loop lets a floor mirror follow the selected reflection
    // depth without recursive GLSL calls. Every reflected segment is independently
    // clipped against both the scene bound and the optional half-space divider.
    for (int bounce = 0; bounce < 16; ++bounce)
    {
        if (bounce >= bounceLimit || throughput < 0.004) break;

        float floorT = floorIntersectionT(origin, direction);

        float sphereB = dot(origin, direction);
        float discriminant = sphereB * sphereB
            - (dot(origin, origin) - uBoundRadius * uBoundRadius);
        if (discriminant < 0.0)
        {
            float userT = intersectUserSphere(origin, direction);
            float sunT = intersectLightSphere(origin, direction);
            if (floorT >= 0.0 && (userT < 0.0 || floorT < userT)
                && (sunT < 0.0 || floorT < sunT))
                reflectedSurfaceColor = radiance + throughput * shadeFloorDiffuseBase(origin + direction * floorT);
            else if (userT >= 0.0 && (sunT < 0.0 || userT < sunT))
                reflectedSurfaceColor = radiance + throughput * shadeUserSphere(origin + direction * userT);
            else if (sunT >= 0.0)
                reflectedSurfaceColor = radiance + throughput * shadeLightSphere(origin + direction * sunT);
            else
                reflectedSurfaceColor = radiance + throughput * sampleStudioEnvironment(direction, roughness);
            return true;
        }

        float root = sqrt(discriminant);
        float travel = max(-sphereB - root, 0.003);
        float travelEnd = min(-sphereB + root, maxTravel);
        if (!clipRayByDivider(origin, direction, travel, travelEnd) || travelEnd <= travel)
        {
            reflectedSurfaceColor = (floorT >= 0.0)
                ? radiance + throughput * shadeFloorDiffuseBase(origin + direction * floorT)
                : radiance + throughput * sampleStudioEnvironment(direction, roughness);
            return true;
        }

        int sampleLimit = min(max(uMaxSteps, 1), 192);
        int fastIterationLimit = min(uMaxIteration, max(96, min(uShadingIterationLimit, 192)));
        vec4 hitPoint = vec4(0.0);
        bool found = false;
        for (int sampleIndex = 0; sampleIndex < 192; ++sampleIndex)
        {
            if (sampleIndex >= sampleLimit || travel > travelEnd) break;
            vec4 candidate = origin + direction * travel;
            float estimatedDistance = 0.0;
            int escapeIteration = (uDistanceEstimationEnabled != 0)
                ? testFractalWithDistance(candidate, fastIterationLimit, estimatedDistance)
                : testFractalLimit(candidate, fastIterationLimit);
            if (escapeIteration < 0)
            {
                int verifiedIteration = (fastIterationLimit >= uMaxIteration)
                    ? -1 : testFractal(candidate);
                if (verifiedIteration < 0)
                {
                    hitPoint = candidate;
                    found = true;
                    break;
                }
                escapeIteration = verifiedIteration;
            }
            float marchStep = max(uStepSize,
                exp2(-2.0 * float(escapeIteration)) / 2.60156715341);
            if (uDistanceEstimationEnabled != 0
                && estimatedDistance > 0.0
                && !isnan(estimatedDistance) && !isinf(estimatedDistance))
            {
                // DE, rather than the artistic fixed step-size setting, controls
                // reflected-ray progress. Keep a small floor for convergence and
                // a conservative cap so narrow fractal features are not skipped.
                float deMinStep = clamp(min(max(uStepSize, 0.001),
                                            estimatedDistance * 0.10), 0.001, 0.02);
                marchStep = clamp(estimatedDistance * 0.35, deMinStep, 0.075);
                travel += marchStep * max(uPreviewStepScale, 1.0);
            }
            else
            {
                travel += clamp(marchStep, max(uStepSize, 0.0025), 0.075)
                         * max(uPreviewStepScale, 1.0);
            }
        }

        if (!found)
        {
            float userT = intersectUserSphere(origin, direction);
            float sunT = intersectLightSphere(origin, direction);
            if (floorT >= 0.0 && (userT < 0.0 || floorT < userT)
                && (sunT < 0.0 || floorT < sunT))
                reflectedSurfaceColor = radiance + throughput * shadeFloorDiffuseBase(origin + direction * floorT);
            else if (userT >= 0.0 && (sunT < 0.0 || userT < sunT))
                reflectedSurfaceColor = radiance + throughput * shadeUserSphere(origin + direction * userT);
            else if (sunT >= 0.0)
                reflectedSurfaceColor = radiance + throughput * shadeLightSphere(origin + direction * sunT);
            else
                reflectedSurfaceColor = radiance + throughput * sampleStudioEnvironment(direction, roughness);
            return true;
        }
        if (floorT >= 0.0 && floorT < travel)
        {
            reflectedSurfaceColor = radiance + throughput * shadeFloorDiffuseBase(origin + direction * floorT);
            return true;
        }

        vec4 normal = normalize(-estimateNormal(hitPoint));
        if (dot(normal, direction) > 0.0) normal = -normal;
        vec4 toLightVector = uLightPosition - hitPoint;
        float lightDistance = length(toLightVector);
        vec4 lightDirection = toLightVector / max(lightDistance, 1e-5);
        float diffuse = max(dot(normal, lightDirection), 0.0);
        if (uDividerEnabled != 0 && !pointIsKept(uLightPosition)) diffuse = 0.0;
        float visibility = 1.0;
        if (uEnableShadows != 0 && diffuse > 0.0)
            visibility = shadowVisibility(hitPoint, normal);
        float attenuation = 1.0 / (1.0 + 0.04 * lightDistance * lightDistance);
        vec3 localColor = fractalAlbedoAt(hitPoint)
            * (0.18 + 0.82 * diffuse * visibility) * attenuation;

        vec4 reflectedDirection = normalize(reflect(direction, normal));
        vec3 environment = sampleStudioEnvironment(reflectedDirection, roughness);
        float ior = max(uMaterialIor, 1.001);
        float f0 = pow((ior - 1.0) / (ior + 1.0), 2.0);
        float cosineView = clamp(-dot(direction, normal), 0.0, 1.0);
        float fresnel = f0 + (1.0 - f0) * pow(1.0 - cosineView, 5.0);
        float reflectance = 0.0;
        if (uMaterialMode == 4) // Mirror: roughness affects blur, not reflected energy.
            reflectance = clamp(uMetallicReflectionStrength / 3.0, 0.0, 1.0);
        else if (uMaterialMode == 1) // Metallic
            reflectance = clamp((0.38 + 0.48 * fresnel)
                * uMetallicReflectionStrength * 0.55, 0.0, 0.94);
        else if (uMaterialMode == 2) // Dielectric
            reflectance = clamp(fresnel * uMetallicReflectionStrength, 0.0, 0.90);
        else if (uMaterialMode == 3) // Glass: follow a tinted, bounded optical branch
            reflectance = clamp(mix(fresnel, 0.22, clamp(uMaterialTransmission, 0.0, 1.0)), 0.02, 0.82);

        vec3 litSurface = localColor;
        // Reflection energy is carried by throughput below. Mixing the
        // environment here as well would apply reflectance twice and make
        // partially reflective mirrors unnaturally dark.
        if (uMaterialMode == 1)
            litSurface = mix(localColor,
                environment * mix(vec3(0.92, 0.88, 0.78), uMonoColor, 0.7), reflectance);
        else if (uMaterialMode == 2)
            litSurface = mix(localColor, environment, reflectance);
        else if (uMaterialMode == 3)
            litSurface *= mix(vec3(1.0), uMonoColor, 0.18);

        radiance += throughput * litSurface * (uMaterialMode == 0 ? 1.0 : (1.0 - reflectance));
        throughput *= reflectance;
        if (uMaterialMode == 0 || throughput < 0.004)
        {
            radiance += throughput * environment;
            reflectedSurfaceColor = radiance;
            return true;
        }

        roughness = clamp(max(roughness, uMaterialRoughness), 0.0, 1.0);
        origin = hitPoint + normal * 0.0035 + reflectedDirection * 0.0035;
        direction = reflectedDirection;
    }

    reflectedSurfaceColor = radiance + throughput * sampleStudioEnvironment(direction, roughness);
    return true;
}
// FRACTAL_FLOOR_REFLECTION_HELPER_END

float intersectLightSphere(vec4 rayOrigin, vec4 rayDirection);
vec3 shadeLightSphere(vec4 spherePoint);
vec3 traceMultiSceneReflectionPath(vec4 rayOrigin, vec4 rayDirection, float roughness, int maxBounces);
vec3 traceMengerReflectionPath(vec4 rayOrigin, vec4 rayDirection, float roughness, int maxBounces);
vec3 tracePrimitiveReflectionPath(vec4 rayOrigin, vec4 rayDirection, float roughness, int maxBounces);

vec3 shadeFloorDiffuseBase(vec4 point)
{
    vec4 normal = vec4(0.0, 1.0, 0.0, 0.0);
    vec4 toLight = uLightPosition - point;
    float lightDistance = length(toLight);
    vec4 lightDirection = toLight / max(lightDistance, 1e-5);
    float diffuse = max(dot(normal, lightDirection), 0.0);
    if (uDividerEnabled != 0 && !pointIsKept(uLightPosition)) diffuse = 0.0;
    float attenuation = 1.0 / (1.0 + 0.04 * lightDistance * lightDistance);
    float visibility = 1.0;
    if (uFloorShadowsEnabled != 0 && uEnableShadows != 0 && diffuse > 0.0)
        visibility = shadowVisibility(point, normal);
    return uFloorColor * (0.18 + 0.82 * diffuse * visibility) * attenuation;
}

vec3 shadeFloor(vec4 point, vec4 incidentDirection, float requestedRoughness)
{
    vec4 normal = vec4(0.0, 1.0, 0.0, 0.0);
    vec3 base = shadeFloorDiffuseBase(point);
    if (uFloorMaterialMode == 0) return base;

    float roughness = clamp(uFloorRoughness, 0.0, 1.0);
    vec4 reflected = normalize(reflect(incidentDirection, normal));
    vec3 environment = sampleStudioEnvironment(reflected, roughness);
    // The explicit light is also an emissive object: catch its reflected image
    // when the ray intersects it and add a broader roughness-aware sun glint.
    vec4 sunRayOrigin = point + normal * 0.004 + reflected * 0.003;
    float reflectedSunT = intersectLightSphere(sunRayOrigin, reflected);
    if (reflectedSunT >= 0.0)
        environment = mix(environment, shadeLightSphere(sunRayOrigin + reflected * reflectedSunT), 0.92);
    vec4 toSunDirection = normalize(uLightPosition - point);
    float sunAlignment = max(dot(reflected, toSunDirection), 0.0);
    if (uDividerEnabled != 0 && !pointIsKept(uLightPosition)) sunAlignment = 0.0;
    float sunExponent = mix(180.0, 5.0, roughness);
    environment += vec3(1.0, 0.72, 0.26) * pow(sunAlignment, sunExponent) * mix(2.4, 0.12, roughness);
    // One bounded scene hit makes the floor useful as a mirror in a multi-object
    // test scene without recursive floor-to-floor reflection.
    // FRACTAL_FLOOR_REFLECTION_DISPATCH_BEGIN
    if (uObjectMode == 0 && uFloorReflectionStrength > 0.001)
    {
        // A reflective floor in Fractal mode sends its ray back into the same
        // bounded fractal. If that reflected ray hits, show the fractal surface
        // shading in the floor rather than the studio environment.
        vec3 fractalReflection;
        if (traceFractalForFloorReflection(
                point + normal * 0.004 + reflected * 0.003, reflected,
                uMaxDistance, fractalReflection))
            environment = fractalReflection;
    }
    // FRACTAL_FLOOR_REFLECTION_DISPATCH_END
    // FLOOR_MULTI_REFLECTION_DISPATCH_BEGIN
    if (uObjectMode == 5 && uFloorReflectionStrength > 0.001 && uMultiBounceEnabled != 0)
    {
        environment = traceMultiSceneReflectionPath(
            point + normal * 0.004 + reflected * 0.003, reflected, roughness, uMaxOpticalBounces);
    }
    // FLOOR_MULTI_REFLECTION_DISPATCH_END
    // FLOOR_MENGER_REFLECTION_DISPATCH_BEGIN
    if (uObjectMode == 4 && uFloorReflectionStrength > 0.001)
    {
        environment = traceMengerReflectionPath(
            point + normal * 0.004 + reflected * 0.003, reflected, roughness, uMaxOpticalBounces);
    }
    // FLOOR_MENGER_REFLECTION_DISPATCH_END
    // PRIMITIVE_REFLECTION_DISPATCH_BEGIN
    if ((uObjectMode == 1 || uObjectMode == 2 || uObjectMode == 3)
        && uFloorReflectionStrength > 0.001)
    {
        environment = tracePrimitiveReflectionPath(
            point + normal * 0.004 + reflected * 0.003, reflected, roughness, uMaxOpticalBounces);
    }
    // PRIMITIVE_REFLECTION_DISPATCH_END
    if (uObjectMode == 5 && uFloorReflectionStrength > 0.001 && uMultiBounceEnabled == 0)
    {
        float secondaryTravel;
        vec4 secondaryPoint;
        int secondaryObject;
        if (traceSimpleSceneRay(point + normal * 0.004 + reflected * 0.003, reflected,
                                min(uMaxDistance, 2.0 * currentClipRadius()), 64,
                                secondaryTravel, secondaryPoint, secondaryObject))
        {
            vec4 secondaryNormal = sceneObjectSurfaceNormalOutward(secondaryPoint, secondaryObject);
            if (dot(secondaryNormal, reflected) > 0.0) secondaryNormal = -secondaryNormal;
            float secondaryDiffuse = max(dot(secondaryNormal, normalize(uLightPosition - secondaryPoint)), 0.0);
            environment = sceneObjectTint(secondaryObject) * (0.18 + 0.82 * secondaryDiffuse)
                        + 0.12 * sampleStudioEnvironment(reflect(reflected, secondaryNormal), roughness);
        }
    }
    float reflectAmount = clamp(uFloorReflectionStrength / 3.0, 0.0, 1.0);
    if (uFloorMaterialMode == 2) // Mirror
        return mix(base, environment * uFloorColor, reflectAmount);
    return mix(base, environment * mix(vec3(0.70), uFloorColor, 0.72), reflectAmount * 0.86);
}

// Secondary reflection paths need environment lookup without invoking the full
// floor shader: shadeFloor already calls the reflection-path helpers, so using
// sampleEnvironmentOrFloor here would create illegal recursive GLSL call paths.
vec3 sampleEnvironmentNoFloor(vec4 rayOrigin, vec4 rayDirection, float roughness)
{
    float dividerStart = 0.0;
    float dividerEnd = max(uMaxDistance, length(uLightPosition - rayOrigin) + 1.0);
    if (!clipRayByDivider(rayOrigin, rayDirection, dividerStart, dividerEnd))
        return sampleStudioEnvironment(rayDirection, roughness);
    if (dividerStart > 0.0) rayOrigin += rayDirection * dividerStart;
    float floorT = floorIntersectionT(rayOrigin, rayDirection);
    float userT = intersectUserSphere(rayOrigin, rayDirection);
    float sunT = intersectLightSphere(rayOrigin, rayDirection);
    if (floorT >= 0.0 && (userT < 0.0 || floorT <= userT) && (sunT < 0.0 || floorT <= sunT))
        return shadeFloorDiffuseBase(rayOrigin + rayDirection * floorT);
    if (userT >= 0.0 && (sunT < 0.0 || userT < sunT))
        return shadeUserSphere(rayOrigin + rayDirection * userT);
    if (sunT >= 0.0)
        return shadeLightSphere(rayOrigin + rayDirection * sunT);
    return sampleStudioEnvironment(rayDirection, roughness);
}

// Numerically solve a signed-distance-field boundary crossing. targetInside=true
// finds an air-to-shell crossing; false finds a shell-to-air crossing. The
// field is cheap for test geometries, so no complex-fractal orbit tests occur.
bool marchGeometryBoundary(
    vec4 rayOrigin,
    vec4 rayDirection,
    bool targetInside,
    float maxTravel,
    int maxSamples,
    out vec4 boundaryPoint
)
{
    float travel = 0.0;
    float previousDistance = geometrySignedDistance(rayOrigin);
    if ((targetInside && previousDistance < 0.0) || (!targetInside && previousDistance > 0.0))
        return false;

    // Keep the loop bound dynamic: optical-path callers budget samples from
    // the selected bounce count, preventing GLSL linkers from unrolling a
    // 192-step marcher inside every bounce.
    for (int sampleIndex = 0; sampleIndex < maxSamples; ++sampleIndex)
    {
        if (travel >= maxTravel)
            break;
        // A shell can be thinner than the generic SDF step. Limit the advance
        // relative to its configured thickness so a ray cannot enter and leave
        // the shell between two positive samples.
        float shellStepCap = clamp(max(uGeometryThickness, 0.002) * 0.25, 0.001, 0.04);
        float stepLength = clamp(abs(previousDistance) * 0.65, 0.0005, shellStepCap);
        float nextTravel = min(travel + stepLength, maxTravel);
        float nextDistance = geometrySignedDistance(rayOrigin + rayDirection * nextTravel);
        bool crossed = targetInside
            ? (previousDistance > 0.0 && nextDistance <= 0.0)
            : (previousDistance < 0.0 && nextDistance >= 0.0);
        if (crossed)
        {
            float lo = travel;
            float hi = nextTravel;
            for (int refine = 0; refine < 7; ++refine)
            {
                float mid = 0.5 * (lo + hi);
                float midDistance = geometrySignedDistance(rayOrigin + rayDirection * mid);
                if (targetInside)
                {
                    if (midDistance > 0.0) lo = mid; else hi = mid;
                }
                else
                {
                    if (midDistance < 0.0) lo = mid; else hi = mid;
                }
            }
            boundaryPoint = rayOrigin + rayDirection * (0.5 * (lo + hi));
            return true;
        }
        travel = nextTravel;
        previousDistance = nextDistance;
    }
    return false;
}

// Forward declaration: the scene-aware clipping radius is defined alongside
// the ray/clip-sphere intersection helper below.
float currentClipRadius();

// Bounded reflection path for the single 4D primitive test scenes. This lets a
// mirror floor actually see the sphere/cube/Clifford torus, and lets a primitive
// mirror see a reflective floor on a later bounce. The same SDF boundary marcher
// used by the primary geometry path is reused here.
vec3 tracePrimitiveReflectionPath(vec4 rayOrigin, vec4 rayDirection,
                                  float roughness, int maxBounces)
{
    int bounceLimit = (uMultiBounceEnabled != 0)
        ? clamp(maxBounces, 1, 16) : 1;
    float travelLimit = max(4.0, min(2.0 * currentClipRadius(), uMaxDistance * 2.0));
    vec3 radiance = vec3(0.0);
    float throughput = 1.0;
    vec4 origin = rayOrigin;
    vec4 direction = normalize(rayDirection);
    float pathRoughness = clamp(roughness, 0.0, 1.0);

    for (int bounce = 0; bounce < 16; ++bounce)
    {
        if (bounce >= bounceLimit || throughput < 0.004) break;

        float floorT = floorIntersectionT(origin, direction);
        vec4 geometryPoint = vec4(0.0);
        bool geometryHit = marchGeometryBoundary(
            origin, direction, true, travelLimit, 256, geometryPoint);
        float geometryT = geometryHit ? length(geometryPoint - origin) : 1e20;

        if (floorT >= 0.0 && floorT < geometryT)
        {
            vec4 floorPoint = origin + direction * floorT;
            vec3 floorBase = shadeFloorDiffuseBase(floorPoint);
            float floorReflectance = 0.0;
            if (uFloorMaterialMode == 2)
                floorReflectance = clamp(uFloorReflectionStrength / 3.0, 0.0, 1.0);
            else if (uFloorMaterialMode == 1)
                floorReflectance = clamp(uFloorReflectionStrength / 3.0, 0.0, 0.94);
            if (floorReflectance <= 0.001)
            {
                radiance += throughput * floorBase;
                return radiance;
            }
            radiance += throughput * floorBase * (1.0 - floorReflectance);
            throughput *= floorReflectance;
            vec4 floorNormal = vec4(0.0, 1.0, 0.0, 0.0);
            direction = normalize(reflect(direction, floorNormal));
            origin = floorPoint + floorNormal * 0.006 + direction * 0.004;
            pathRoughness = max(pathRoughness, clamp(uFloorRoughness, 0.0, 1.0));
            continue;
        }

        if (!geometryHit)
        {
            radiance += throughput * sampleEnvironmentNoFloor(origin, direction, pathRoughness);
            return radiance;
        }

        vec4 outwardNormal = normalize(geometrySurfaceNormalOutward(geometryPoint));
        vec4 normal = dot(direction, outwardNormal) < 0.0 ? outwardNormal : -outwardNormal;
        vec4 toLightVector = uLightPosition - geometryPoint;
        float lightDistance = length(toLightVector);
        vec4 lightDirection = toLightVector / max(lightDistance, 1e-5);
        float diffuse = max(dot(normal, lightDirection), 0.0);
        float visibility = 1.0;
        if (uEnableShadows != 0 && diffuse > 0.0)
            visibility = shadowVisibility(geometryPoint, normal);
        float pattern = 0.5 + 0.5 * sin(dot(geometryPoint, vec4(6.0, 4.5, 3.5, 5.2)));
        vec3 objectColor = (uObjectMode == 6)
            ? complexGraphPalette(geometryPoint)
            : mix(uMonoColor * 0.45 + vec3(0.10, 0.13, 0.18),
                  uMonoColor, 0.30 + 0.45 * pattern);
        objectColor = applySceneAxisOverlay(geometryPoint, objectColor);
        float attenuation = 1.0 / (1.0 + 0.04 * lightDistance * lightDistance);
        vec3 localColor = objectColor * (0.18 + 0.82 * diffuse * visibility) * attenuation;

        float ior = max(uMaterialIor, 1.001);
        float f0 = pow((ior - 1.0) / (ior + 1.0), 2.0);
        float cosineView = clamp(-dot(direction, normal), 0.0, 1.0);
        float fresnel = f0 + (1.0 - f0) * pow(1.0 - cosineView, 5.0);
        float reflectance = 0.0;
        if (uMaterialMode == 4)
            reflectance = clamp(uMetallicReflectionStrength / 3.0, 0.0, 1.0);
        else if (uMaterialMode == 1)
            reflectance = clamp((0.38 + 0.48 * fresnel) * uMetallicReflectionStrength * 0.55, 0.0, 0.94);
        else if (uMaterialMode == 2 || uMaterialMode == 3)
            reflectance = clamp(fresnel * max(uMetallicReflectionStrength, 0.15), 0.0, 0.92);

        radiance += throughput * localColor * (1.0 - reflectance);
        throughput *= reflectance;
        if (throughput < 0.004) return radiance;
        direction = normalize(reflect(direction, normal));
        origin = geometryPoint + normal * 0.006 + direction * 0.004;
        pathRoughness = max(pathRoughness, clamp(uMaterialRoughness, 0.0, 1.0));
    }
    return radiance + throughput * sampleEnvironmentNoFloor(origin, direction, pathRoughness);
}

// Adaptive SDF intersection for secondary paths in a multi-object scene.
// The step is proportional to |SDF| and has a deliberately tiny lower bound,
// preventing thin shell interfaces from being skipped. A sign-changing bracket
// is refined rather than relying only on an epsilon-distance hit.


// One shared, bounded optical path for multi-object scenes. Glass follows a
// transmitted path through successive shell boundaries (reflecting on TIR);
// metallic, dielectric and mirror materials follow a multi-hit reflection path.
// Keeping a single iterative tracer avoids duplicating large nested SDF loops.
// One shared, bounded optical path for multi-object scenes. Instead of nesting
// a ray-march loop inside a bounce loop, this loop tracks the current ray segment
// and resets its travel distance whenever an interface redirects the ray.
// This bounds total field evaluations and avoids nested-loop shader expansion.
// Shared bounded multi-object optical path. Mirror/metal/dielectric materials
// repeatedly reflect; Glass follows one refracted branch through successive
// shell boundaries, including total-internal-reflection bounces. Only one
// secondary ray-march loop is present in this routine.
// MULTI_REFLECTION_HELPER_BEGIN
// Bounded multi-bounce reflection for the explicit multi-object scene. Kept
// separate from Menger traversal so the normal scene shader variant stays small.
vec3 traceMultiSceneReflectionPath(vec4 rayOrigin, vec4 rayDirection,
                                   float roughness, int maxBounces)
{
    int bounceLimit = clamp(maxBounces, 1, 16);
    int raySteps = 40; // Only numerical torus candidates use this budget; sphere/cube hits stay analytic.
    float travelLimit = max(4.0, min(2.0 * currentClipRadius(), uMaxDistance * 2.0));
    vec3 radiance = vec3(0.0);
    float throughput = 1.0;
    vec4 origin = rayOrigin;
    vec4 direction = normalize(rayDirection);
    int bounce = 0;
    while (bounce < bounceLimit)
    {
        float hitTravel;
        vec4 point;
        int objectIndex;
        float floorT = floorIntersectionT(origin, direction);
        bool objectHit = traceSimpleSceneRay(origin, direction, travelLimit, raySteps,
                                             hitTravel, point, objectIndex);
        if (floorT >= 0.0 && (!objectHit || floorT < hitTravel))
        {
            radiance += throughput * shadeFloorDiffuseBase(origin + direction * floorT);
            return radiance;
        }
        if (!objectHit)
        {
            radiance += throughput * sampleEnvironmentNoFloor(origin, direction, roughness);
            return radiance;
        }
        vec4 outwardNormal = sceneObjectSurfaceNormalOutward(point, objectIndex);
        bool entering = dot(direction, outwardNormal) < 0.0;
        vec4 normal = entering ? outwardNormal : -outwardNormal;
        vec4 toLight = normalize(uLightPosition - point);
        float diffuse = max(dot(normal, toLight), 0.0);
        vec3 objectColor = sceneObjectTint(objectIndex);
        int objectMode = sceneObjectMaterialMode(objectIndex);
        float objectRoughness = sceneObjectRoughness(objectIndex);
        float objectIor = sceneObjectIor(objectIndex);
        float objectTransmission = sceneObjectTransmission(objectIndex);
        float objectStrength = clamp(sceneObjectReflectionStrength(objectIndex), 0.0, 3.0);
        float safeIor = max(objectIor, 1.001);
        float f0 = pow((safeIor - 1.0) / (safeIor + 1.0), 2.0);
        float cosineView = clamp(-dot(direction, normal), 0.0, 1.0);
        float fresnel = f0 + (1.0 - f0) * pow(1.0 - cosineView, 5.0);
        if (objectMode == 3) // Follow the transmitted branch for per-object glass.
        {
            vec4 nextDirection = refract(direction, normal, entering ? (1.0 / safeIor) : safeIor);
            if (dot(nextDirection, nextDirection) < 1e-8)
            {
                direction = normalize(reflect(direction, normal));
                throughput *= max(fresnel, 0.85);
            }
            else
            {
                direction = normalize(nextDirection);
                throughput *= (1.0 - fresnel) * objectTransmission;
            }
            radiance += throughput * objectColor * (0.025 + 0.08 * diffuse);
            origin = point + direction * 0.006;
            bounce++;
            if (throughput < 0.008) return radiance + throughput * sampleEnvironmentNoFloor(origin, direction, objectRoughness);
            continue;
        }
        if (objectMode == 0) // Standard is a terminal, normally shaded object.
        {
            radiance += throughput * objectColor * (0.20 + 0.80 * diffuse);
            return radiance + throughput * sampleEnvironmentNoFloor(origin, direction, objectRoughness) * 0.05;
        }
        float reflectance;
        if (objectMode == 4)
            reflectance = clamp(objectStrength / 3.0, 0.0, 1.0);
        else if (objectMode == 1)
            reflectance = clamp((0.38 + 0.48 * fresnel) * objectStrength * 0.55, 0.0, 0.94);
        else
            reflectance = clamp(fresnel * objectStrength, 0.0, 0.90);
        radiance += throughput * objectColor * (0.20 + 0.80 * diffuse)
                  * (1.0 - reflectance) * 0.42;
        throughput *= reflectance;
        if (throughput < 0.008)
        {
            radiance += throughput * sampleEnvironmentNoFloor(origin, direction, objectRoughness);
            return radiance;
        }
        direction = normalize(reflect(direction, normal));
        roughness = objectRoughness;
        origin = point + normal * 0.0035 + direction * 0.0035;
        bounce++;
    }
    return radiance + throughput * sampleEnvironmentNoFloor(origin, direction, roughness);
}
// MULTI_REFLECTION_HELPER_END

// MENGER_REFLECTION_HELPER_BEGIN
// Menger-specific reflected path. Its cell-face DDA is kept out of the regular
// multi-object path to avoid inflating that shader's optimization/link workload.
vec3 traceMengerReflectionPath(vec4 rayOrigin, vec4 rayDirection,
                               float roughness, int maxBounces)
{
    int bounceLimit = (uMultiBounceEnabled != 0) ? clamp(maxBounces, 1, 16) : 1;
    float travelLimit = max(4.0, min(2.0 * currentClipRadius(), uMaxDistance * 2.0));
    float leafSize = (2.0 * max(uGeometryRadius, 0.15))
                   / pow(3.0, float(clamp(uMengerIterations, 1, 7)));
    float offset = max(1e-6, min(0.008, leafSize * 0.08));
    vec3 radiance = vec3(0.0);
    float throughput = 1.0;
    vec4 origin = rayOrigin;
    vec4 direction = normalize(rayDirection);
    int bounce = 0;
    while (bounce < bounceLimit)
    {
        float floorT = floorIntersectionT(origin, direction);
        float hitTravel;
        vec4 outwardNormal;
        bool objectHit = traceMengerBoundary(origin, direction, 0.0, travelLimit,
                                             hitTravel, outwardNormal);
        if (floorT >= 0.0 && (!objectHit || floorT < hitTravel))
        {
            radiance += throughput * shadeFloorDiffuseBase(origin + direction * floorT);
            return radiance;
        }
        if (!objectHit)
        {
            radiance += throughput * sampleEnvironmentNoFloor(origin, direction, roughness);
            return radiance;
        }
        vec4 point = origin + direction * hitTravel;
        vec4 normal = normalize(outwardNormal);
        if (dot(normal, direction) > 0.0) normal = -normal;
        float diffuse = max(dot(normal, normalize(uLightPosition - point)), 0.0);
        vec3 objectColor = vec3(0.78, 0.84, 0.94);
        float safeIor = max(uMaterialIor, 1.001);
        float f0 = pow((safeIor - 1.0) / (safeIor + 1.0), 2.0);
        float cosineView = clamp(-dot(direction, normal), 0.0, 1.0);
        float fresnel = f0 + (1.0 - f0) * pow(1.0 - cosineView, 5.0);
        float reflectance;
        if (uMaterialMode == 4)
            reflectance = clamp(uMetallicReflectionStrength / 3.0, 0.0, 1.0);
        else if (uMaterialMode == 1)
            reflectance = clamp((0.38 + 0.48 * fresnel) * uMetallicReflectionStrength * 0.55, 0.0, 0.94);
        else
            reflectance = clamp(fresnel * uMetallicReflectionStrength, 0.0, 0.90);
        radiance += throughput * objectColor * (0.20 + 0.80 * diffuse)
                  * (1.0 - reflectance) * 0.42;
        throughput *= reflectance;
        if (throughput < 0.008)
        {
            radiance += throughput * sampleStudioEnvironment(direction, roughness);
            return radiance;
        }
        direction = normalize(reflect(direction, normal));
        origin = point + normal * offset + direction * offset;
        bounce++;
    }
    return radiance + throughput * sampleStudioEnvironment(direction, roughness);
}
// MENGER_REFLECTION_HELPER_END

// MULTI_TRANSMISSION_HELPER_BEGIN
// Iteratively follow one transmitted path through the multi-object scene. The
// ray can leave a shell, cross air, enter another object, and undergo total
// internal reflection. Fresnel throughput avoids exponential branch splitting.
vec3 traceMultiSceneTransmissionPath(
    vec4 entryPoint, vec4 incidentDirection, vec4 outwardEntryNormal,
    float ior, float roughness, float transmission, vec3 tint, out float pathFound
)
{
    pathFound = 0.0;
    vec4 entryNormal = normalize(outwardEntryNormal);
    if (dot(entryNormal, incidentDirection) > 0.0) entryNormal = -entryNormal;
    vec4 direction = refract(incidentDirection, entryNormal, 1.0 / max(ior, 1.001));
    if (dot(direction, direction) < 1e-8) return vec3(0.0);
    direction = normalize(direction);
    float epsilon = 0.003;
    vec4 origin = entryPoint - entryNormal * epsilon + direction * epsilon;
    bool inSolid = true;
    float throughput = 1.0;
    float solidDistance = 0.0;
    vec3 radiance = vec3(0.0);
    transmission = clamp(transmission, 0.0, 1.0);
    tint = mix(vec3(1.0), tint, 0.18);
    int bounceLimit = clamp(uMaxOpticalBounces, 1, 16);
    int raySteps = 40; // Only numerical torus candidates use this budget; sphere/cube hits stay analytic.
    float travelLimit = max(4.0, min(2.0 * currentClipRadius(), uMaxDistance * 2.0));
    int interfaceIndex = 0;
    while (interfaceIndex < bounceLimit)
    {
        float hitTravel;
        vec4 point;
        int objectIndex;
        bool objectHit = traceSimpleSceneRay(origin, direction, travelLimit, raySteps,
                                             hitTravel, point, objectIndex);
        float floorT = floorIntersectionT(origin, direction);
        if (floorT >= 0.0 && (!objectHit || floorT < hitTravel))
        {
            vec3 absorptionFloor = exp(-vec3(0.42, 0.18, 0.08)
                                      * (1.0 - transmission) * solidDistance);
            pathFound = 1.0;
            return radiance + shadeFloorDiffuseBase(origin + direction * floorT) * tint * absorptionFloor * throughput;
        }
        if (!objectHit)
        {
            vec3 absorption = exp(-vec3(0.42, 0.18, 0.08)
                                  * (1.0 - transmission) * solidDistance);
            pathFound = 1.0;
            return radiance + sampleEnvironmentNoFloor(origin, direction, roughness) * tint * absorption * throughput;
        }
        if (inSolid) solidDistance += hitTravel;
        int hitMode = sceneObjectMaterialMode(objectIndex);
        float objectIor = sceneObjectIor(objectIndex);
        float objectTransmission = sceneObjectTransmission(objectIndex);
        float objectRoughness = sceneObjectRoughness(objectIndex);
        float objectStrength = sceneObjectReflectionStrength(objectIndex);
        vec3 objectTint = sceneObjectTint(objectIndex);
        vec4 outwardNormal = sceneObjectSurfaceNormalOutward(point, objectIndex);
        bool enteringObject = dot(direction, outwardNormal) < 0.0;
        vec4 normal = enteringObject ? outwardNormal : -outwardNormal;
        float safeObjectIor = max(objectIor, 1.001);
        float cosine = clamp(-dot(direction, normal), 0.0, 1.0);
        float f0 = pow((safeObjectIor - 1.0) / (safeObjectIor + 1.0), 2.0);
        float fresnel = f0 + (1.0 - f0) * pow(1.0 - cosine, 5.0);
        if (hitMode == 0) // Standard surfaces terminate a transmissive path.
        {
            pathFound = 1.0;
            return objectTint * (0.20 + 0.80 * max(dot(normal, normalize(uLightPosition - point)), 0.0)) * throughput;
        }
        if (hitMode == 1 || hitMode == 2 || hitMode == 4) // A non-glass object reflects the path.
        {
            float reflectance = hitMode == 4
                ? clamp(objectStrength / 3.0, 0.0, 1.0)
                : (hitMode == 1
                    ? clamp((0.32 + 0.55 * fresnel) * objectStrength * 0.55, 0.0, 0.94)
                    : clamp(fresnel * max(1.0, objectStrength), 0.03, 0.90));
            radiance += throughput * objectTint * (0.20 + 0.80 * max(dot(normal, normalize(uLightPosition - point)), 0.0)) * (1.0 - reflectance) * 0.35;
            throughput *= reflectance;
            direction = normalize(reflect(direction, normal));
            origin = point + normal * epsilon + direction * epsilon;
            roughness = objectRoughness;
            interfaceIndex++;
            if (throughput < 0.002) { pathFound = 1.0; return radiance + throughput * sampleEnvironmentNoFloor(origin, direction, roughness); }
            continue;
        }
        float eta = enteringObject ? (1.0 / safeObjectIor) : max(ior, 1.001);
        vec4 nextDirection = refract(direction, normal, eta);
        if (dot(nextDirection, nextDirection) < 1e-8)
        {
            direction = normalize(reflect(direction, normal));
            throughput *= max(fresnel, 0.85);
            origin = point + normal * epsilon + direction * epsilon;
        }
        else
        {
            throughput *= (1.0 - fresnel) * objectTransmission;
            direction = normalize(nextDirection);
            inSolid = enteringObject;
            ior = enteringObject ? safeObjectIor : 1.0;
            transmission = objectTransmission;
            tint = mix(vec3(1.0), objectTint, 0.18);
            origin = point - normal * epsilon + direction * epsilon;
        }
        if (throughput < 0.002)
        {
            pathFound = 1.0;
            return radiance + sampleEnvironmentNoFloor(origin, direction, roughness) * tint * throughput;
        }
        interfaceIndex++;
    }
    vec3 absorption = exp(-vec3(0.42, 0.18, 0.08)
                          * (1.0 - transmission) * solidDistance);
    pathFound = 1.0;
    return radiance + sampleEnvironmentNoFloor(origin, direction, roughness) * tint * absorption * throughput;
}
// MULTI_TRANSMISSION_HELPER_END

// Trace the transmissive side of a glass material. For the fractal, intersect
// the far side of the bounding sphere and march BACK toward the fractal.
// Test geometries instead trace all four boundaries of the hollow shell:
// enter front wall, exit into cavity, enter back wall, exit to environment.
// In fractal mode, exterior samples commonly escape early; every pair of
// recurrence steps shares one branch test. A candidate surface is verified
// with a bounded larger cap
// and refined with binary search. This remains an approximation because points
// escaping after the verification cap are treated as interior.
vec3 traceGlassTransmission(
    vec4 entryPoint,
    vec4 incidentDirection,
    vec4 outwardEntryNormal,
    float ior,
    float roughness,
    float transmission,
    vec3 glassTint,
    out float pathFound
)
{
    pathFound = 0.0;
    if (uObjectMode == 5 && uMultiBounceEnabled != 0)
        return traceMultiSceneTransmissionPath(entryPoint, incidentDirection, outwardEntryNormal, ior, roughness, transmission, glassTint, pathFound);
    vec4 entryNormal = normalize(outwardEntryNormal);
    if (dot(entryNormal, incidentDirection) > 0.0)
        entryNormal = -entryNormal;

    vec4 insideDirection = refract(incidentDirection, entryNormal, 1.0 / max(ior, 1.001));
    if (dot(insideDirection, insideDirection) < 1e-8)
        return vec3(0.0); // Entry total internal reflection / degenerate normal.

    float rayEpsilon = (uObjectMode != 0)
        ? min(max(0.003, uGeometryThickness * 0.20), uGeometryThickness * 0.45)
        : max(0.002, uNormalEpsilon * 1.5);
    if (uObjectMode == 4)
    {
        float entryLeafSize = (2.0 * max(uGeometryRadius, 0.15)) / pow(3.0, float(clamp(uMengerIterations, 1, 7)));
        rayEpsilon = max(1e-6, min(0.001, entryLeafSize * 0.04));
    }
    vec4 insideOrigin = entryPoint + insideDirection * rayEpsilon;
    int pathSteps = clamp(uGlassPathSteps, 12, 192);
    float dividerPathStart = 0.0;
    float dividerPathEnd = max(uMaxDistance, 0.0);
    if (!clipRayByDivider(insideOrigin, insideDirection, dividerPathStart, dividerPathEnd))
        return vec3(0.0);
    insideOrigin += insideDirection * dividerPathStart;
    float dividerPathLength = max(0.0, dividerPathEnd - dividerPathStart);

    if (uObjectMode == 4)
    {
        float leafSize = (2.0 * max(uGeometryRadius, 0.15)) / pow(3.0, float(clamp(uMengerIterations, 1, 7)));
        float interfaceEpsilon = max(1e-6, min(0.001, leafSize * 0.04));
        vec4 pathOrigin = insideOrigin;
        vec4 pathDirection = normalize(insideDirection);
        bool inSolid = mengerIsSolid(pathOrigin);
        if (!inSolid) return vec3(0.0);
        float accumulatedSolidLength = 0.0;
        float interfaceTransmission = 1.0;
        transmission = clamp(transmission, 0.0, 1.0);
        vec3 tint = mix(vec3(1.0), glassTint, 0.18);

        // A ray may leave one retained cell into a hole, cross empty space, and
        // enter another retained cell. Trace a bounded number of interfaces;
        // stop as soon as it exits the sponge's outer box into the environment.
        // Normal Glass mode keeps the legacy 12-interface safety cap. When
        // multi-bounce is enabled, the user-configured 1..16 limit controls
        // the Menger path as it does for reflective and multi-object paths.
        int mengerInterfaceLimit = (uMultiBounceEnabled != 0)
            ? clamp(uMaxOpticalBounces, 1, 16) : 12;
        int interfaceIndex = 0;
        while (interfaceIndex < mengerInterfaceLimit)
        {
            float boundaryTravel;
            vec4 outwardNormal;
            if (!traceMengerBoundary(pathOrigin, pathDirection, 0.0,
                                     min(4.0 * max(uGeometryRadius, 0.15), dividerPathLength),
                                     boundaryTravel, outwardNormal))
                return vec3(0.0);
            if (inSolid) accumulatedSolidLength += boundaryTravel;
            vec4 boundaryPoint = pathOrigin + pathDirection * boundaryTravel;
            vec4 interfaceNormal = normalize(outwardNormal);
            float eta;
            if (inSolid)
            {
                // Solid -> void: flip outward normal to oppose the incident ray.
                interfaceNormal = -interfaceNormal;
                if (dot(interfaceNormal, pathDirection) > 0.0) interfaceNormal = -interfaceNormal;
                eta = max(ior, 1.001);
            }
            else
            {
                // Void -> solid: outward normal already points against an entering ray.
                if (dot(interfaceNormal, pathDirection) > 0.0) interfaceNormal = -interfaceNormal;
                eta = 1.0 / max(ior, 1.001);
            }
            vec4 nextDirection = refract(pathDirection, interfaceNormal, eta);
            if (dot(nextDirection, nextDirection) < 1e-8) return vec3(0.0);
            nextDirection = normalize(nextDirection);
            float cosineInterface = clamp(-dot(pathDirection, interfaceNormal), 0.0, 1.0);
            float f0 = pow((ior - 1.0) / (ior + 1.0), 2.0);
            float fresnelInterface = f0 + (1.0 - f0) * pow(1.0 - cosineInterface, 5.0);
            interfaceTransmission *= (1.0 - fresnelInterface) * transmission;

            pathOrigin = boundaryPoint + nextDirection * interfaceEpsilon;
            pathDirection = nextDirection;
            float radius = max(uGeometryRadius, 0.15);
            bool outsideBounds = any(lessThan(pathOrigin, vec4(-radius))) || any(greaterThan(pathOrigin, vec4(radius)));
            if (outsideBounds)
            {
                vec3 absorption = exp(-vec3(0.42, 0.18, 0.08) * (1.0 - transmission) * accumulatedSolidLength);
                pathFound = 1.0;
                return sampleEnvironmentNoFloor(pathOrigin + pathDirection * interfaceEpsilon, pathDirection, roughness) * tint * absorption * interfaceTransmission;
            }
            inSolid = mengerIsSolid(pathOrigin);
            interfaceIndex++;
        }
        return vec3(0.0); // Interface budget exhausted; caller uses surface fallback.
    }

    if (uObjectMode != 0)
    {
        // Get securely inside the shell despite small primary-ray hit tolerance
        // errors; stop as soon as the signed-distance field confirms material.
        vec4 shellOrigin = insideOrigin;
        float startField = geometrySignedDistance(shellOrigin);
        float nudge = max(0.0015, min(uGeometryThickness * 0.12, 0.01));
        for (int nudgeStep = 0; nudgeStep < 12; ++nudgeStep)
        {
            if (startField < 0.0) break;
            shellOrigin += insideDirection * nudge;
            startField = geometrySignedDistance(shellOrigin);
        }
        if (startField >= 0.0)
            return vec3(0.0);

        float maximumSegment = min(dividerPathLength, min(uMaxDistance, 2.0 * currentClipRadius()));
        float interfaceEpsilon = max(0.0015, min(uGeometryThickness * 0.18, 0.008));
        vec4 firstInnerBoundary;
        if (!marchGeometryBoundary(shellOrigin, insideDirection, false, maximumSegment, pathSteps, firstInnerBoundary))
            return vec3(0.0);

        vec4 normal1 = normalize(estimateGlassNormal(firstInnerBoundary));
        if (dot(normal1, insideDirection) > 0.0) normal1 = -normal1;
        vec4 cavityDirection = refract(insideDirection, normal1, max(ior, 1.001));
        if (dot(cavityDirection, cavityDirection) < 1e-8) return vec3(0.0);
        float f0 = pow((ior - 1.0) / (ior + 1.0), 2.0);
        float cosine1 = clamp(-dot(insideDirection, normal1), 0.0, 1.0);
        float fresnel1 = f0 + (1.0 - f0) * pow(1.0 - cosine1, 5.0);
        float frontWallLength = length(firstInnerBoundary - entryPoint);

        vec4 cavityOrigin = firstInnerBoundary + cavityDirection * interfaceEpsilon;
        vec4 secondInnerBoundary;
        if (!marchGeometryBoundary(cavityOrigin, cavityDirection, true, maximumSegment, pathSteps, secondInnerBoundary))
            return vec3(0.0);

        vec4 normal2 = normalize(estimateGlassNormal(secondInnerBoundary));
        if (dot(normal2, cavityDirection) > 0.0) normal2 = -normal2;
        vec4 backWallDirection = refract(cavityDirection, normal2, 1.0 / max(ior, 1.001));
        if (dot(backWallDirection, backWallDirection) < 1e-8) return vec3(0.0);
        float cosine2 = clamp(-dot(cavityDirection, normal2), 0.0, 1.0);
        float fresnel2 = f0 + (1.0 - f0) * pow(1.0 - cosine2, 5.0);

        vec4 backWallOrigin = secondInnerBoundary + backWallDirection * interfaceEpsilon;
        vec4 outerExitBoundary;
        if (!marchGeometryBoundary(backWallOrigin, backWallDirection, false, maximumSegment, pathSteps, outerExitBoundary))
            return vec3(0.0);

        vec4 normal3 = normalize(estimateGlassNormal(outerExitBoundary));
        if (dot(normal3, backWallDirection) > 0.0) normal3 = -normal3;
        vec4 outgoingDirection = refract(backWallDirection, normal3, max(ior, 1.001));
        if (dot(outgoingDirection, outgoingDirection) < 1e-8) return vec3(0.0);
        float cosine3 = clamp(-dot(backWallDirection, normal3), 0.0, 1.0);
        float fresnel3 = f0 + (1.0 - f0) * pow(1.0 - cosine3, 5.0);

        float backWallLength = length(outerExitBoundary - secondInnerBoundary);
        transmission = clamp(transmission, 0.0, 1.0);
        vec3 tint = mix(vec3(1.0), glassTint, 0.18);
        vec3 absorption = exp(-vec3(0.42, 0.18, 0.08) * (1.0 - transmission) * (frontWallLength + backWallLength));
        float interfaceTransmission = (1.0 - fresnel1) * (1.0 - fresnel2) * (1.0 - fresnel3);
        pathFound = 1.0;
        return sampleEnvironmentNoFloor(outerExitBoundary + outgoingDirection * interfaceEpsilon, outgoingDirection, roughness) * tint * absorption * interfaceTransmission;
    }

    // Positive intersection with the far side of the clipping/bounding sphere.
    float sphereB = dot(insideOrigin, insideDirection);
    float discriminant = sphereB * sphereB
        - (dot(insideOrigin, insideOrigin) - uBoundRadius * uBoundRadius);
    if (discriminant <= 1e-8)
        return vec3(0.0);

    float farDistance = min(-sphereB + sqrt(discriminant), dividerPathLength);
    if (farDistance <= rayEpsilon)
        return vec3(0.0);

    vec4 farOrigin = insideOrigin + insideDirection * max(farDistance - rayEpsilon, 0.0);
    vec4 reverseDirection = -insideDirection;
    float totalTravel = max(farDistance - 2.0 * rayEpsilon, 0.0);
    float dividerTravelStart = 0.0;
    float dividerTravelEnd = totalTravel;
    if (!clipRayByDivider(farOrigin, reverseDirection, dividerTravelStart, dividerTravelEnd))
        return vec3(0.0);
    farOrigin += reverseDirection * dividerTravelStart;
    totalTravel = max(0.0, dividerTravelEnd - dividerTravelStart);
    int lowLimit = min(uMaxIteration, clamp(uGlassIterationCap, 8, 512));
    int verifyLimit = min(uMaxIteration, max(lowLimit * 3, 192));

    float travel = 0.0;
    float lastOutsideTravel = 0.0;
    bool hadOutsideSample = false;

    for (int step = 0; step < 192; ++step)
    {
        if (step >= pathSteps || travel > totalTravel)
            break;

        vec4 candidate = farOrigin + reverseDirection * travel;
        int escapeIteration = testFractalLimitSparse(candidate, lowLimit);
        if (escapeIteration < 0)
        {
            // A low-cap non-escape is ambiguous. Only promote it to a surface
            // bracket if it also survives the bounded verification iteration cap.
            int verified = testFractalLimitSparse(candidate, verifyLimit);
            if (verified < 0)
            {
                float outsideT = lastOutsideTravel;
                float insideT = travel;
                if (hadOutsideSample)
                {
                    // Five boundary refinements cost only five capped orbit tests.
                    for (int refine = 0; refine < 5; ++refine)
                    {
                        float midT = 0.5 * (outsideT + insideT);
                        vec4 midPoint = farOrigin + reverseDirection * midT;
                        if (testFractalLimitSparse(midPoint, verifyLimit) < 0)
                            insideT = midT;
                        else
                            outsideT = midT;
                    }
                }

                vec4 exitPoint = farOrigin + reverseDirection * (0.5 * (outsideT + insideT));
                // estimateNormal() points inward for this insideSet convention.
                vec4 inwardExitNormal = normalize(estimateGlassNormal(exitPoint));
                if (dot(inwardExitNormal, insideDirection) > 0.0)
                    inwardExitNormal = -inwardExitNormal;
                vec4 outgoingDirection = refract(insideDirection, inwardExitNormal, max(ior, 1.001));
                if (dot(outgoingDirection, outgoingDirection) < 1e-8)
                    return vec3(0.0); // TIR: keep the surface-color fallback.

                float exitCosine = clamp(-dot(insideDirection, inwardExitNormal), 0.0, 1.0);
                float f0 = pow((ior - 1.0) / (ior + 1.0), 2.0);
                float exitFresnel = f0 + (1.0 - f0) * pow(1.0 - exitCosine, 5.0);
                vec3 tint = mix(vec3(1.0), glassTint, 0.20);
                float interiorLength = length(exitPoint - entryPoint);
                float absorption = clamp(transmission, 0.0, 1.0);
                vec3 attenuation = exp(-vec3(0.42, 0.18, 0.08) * (1.0 - absorption) * interiorLength);
                vec3 exitEnvironment = sampleEnvironmentNoFloor(exitPoint + outgoingDirection * rayEpsilon, outgoingDirection, roughness);
                pathFound = 1.0;
                return exitEnvironment * tint * attenuation * (1.0 - exitFresnel);
            }
            // A late-escaping exterior point: continue toward the volume using
            // its higher escape count to reduce the step near the boundary.
            escapeIteration = verified;
        }

        lastOutsideTravel = travel;
        hadOutsideSample = true;
        float normalizedEscape = clamp(float(escapeIteration) / float(max(lowLimit, 1)), 0.0, 1.0);
        float baseStep = max(totalTravel / float(pathSteps), 0.006);
        float adaptiveStep = mix(0.12, 0.018, normalizedEscape);
        // At least one base interval of progress per sample guarantees that the
        // bounded step budget can reach the near side; extra progress is allowed
        // for clearly exterior points far from the surface.
        float marchStep = max(baseStep, min(adaptiveStep, 1.5 * baseStep));
        travel = min(travel + marchStep, totalTravel + 1e-5);
    }

    return vec3(0.0); // No reliable far-side crossing within this bounded budget.
}


vec3 calculateLightGlow(
    vec4 rayOrigin,
    vec4 rayDirection,
    out float lightDepth
)
{
    if (!pointIsKept(uLightPosition))
    {
        lightDepth = -1.0;
        return vec3(0.0);
    }
    float glowStart = 0.0;
    float glowEnd = max(uMaxDistance, length(uLightPosition - rayOrigin) + 1.0);
    if (!clipRayByDivider(rayOrigin, rayDirection, glowStart, glowEnd))
    {
        lightDepth = -1.0;
        return vec3(0.0);
    }
    if (glowStart > 0.0) rayOrigin += rayDirection * glowStart;
    vec4 offset = uLightPosition - rayOrigin;

    lightDepth = dot(offset, rayDirection);
    if (lightDepth < 0.0 || lightDepth > glowEnd - glowStart)
    {
        lightDepth = -1.0;
        return vec3(0.0);
    }

    vec4 closestPoint =
        rayOrigin + lightDepth * rayDirection;

    // The glow only needs squared distance, so avoid an unnecessary square root.
    vec4 rayOffset = uLightPosition - closestPoint;
    float distanceSquared = dot(rayOffset, rayOffset);

    float glow = exp(-distanceSquared * 80.0);
    float core = exp(-distanceSquared * 1500.0);

    vec3 color =
        vec3(1.0, 0.75, 0.25) * glow
        + vec3(1.0, 0.95, 0.8) * core * 3.0;

    return lightDepth > 0.0 ? color : vec3(0.0);
}


// ------------------------------------------------------------
// Ray / clipping-sphere intersection
// ------------------------------------------------------------

float currentClipRadius()
{
    // The complex graph is unbounded; secondary paths use the configured travel
    // distance instead of the unrelated primitive/fractal scene bounding sphere.
    if (uObjectMode == 6) return max(uMaxDistance, 1.0);
    return (uObjectMode == 5) ? uSceneClipRadius : uBoundRadius;
}

bool intersectClipSphere(
    vec4 rayOrigin,
    vec4 rayDirection,
    out float tStart,
    out float tEnd
)
{
    if (uObjectMode == 6)
    {
        tStart = 0.0;
        tEnd = max(uMaxDistance, 1.0);
        return true;
    }
    float clipRadius = currentClipRadius();
    float b = dot(rayOrigin, rayDirection);

    float discriminant =
        b * b
        - (dot(rayOrigin, rayOrigin)
           - clipRadius * clipRadius);

    if (discriminant < 0.0)
        return false;

    float root = sqrt(discriminant);
    float tNear = -b - root;
    float tFar = -b + root;

    tStart = max(tNear, 0.0);
    tEnd = min(tFar, uMaxDistance);

    return tStart <= tEnd && tFar >= 0.0;
}


// ------------------------------------------------------------
// Visible 4D light sphere
// ------------------------------------------------------------

float intersectLightSphere(
    vec4 rayOrigin,
    vec4 rayDirection
)
{
    if (!pointIsKept(uLightPosition)) return -1.0;
    vec4 offset = rayOrigin - uLightPosition;

    float b = dot(offset, rayDirection);

    float c =
        dot(offset, offset)
        - uLightRadius * uLightRadius;

    float discriminant = b * b - c;

    if (discriminant < 0.0)
        return -1.0;

    float root = sqrt(discriminant);

    float t0 = -b - root;
    float t1 = -b + root;

    if (t0 >= 0.0 && pointIsKept(rayOrigin + rayDirection * t0))
        return t0;

    if (t1 >= 0.0 && pointIsKept(rayOrigin + rayDirection * t1))
        return t1;

    return -1.0;
}


vec3 shadeLightSphere(vec4 spherePoint)
{
    vec4 normal = normalize(spherePoint - uLightPosition);

    vec4 highlightDir =
        normalize(vec4(-0.4, 0.6, -0.2, 0.7));

    float highlight = max(dot(normal, highlightDir), 0.0);
    float lighting = 0.35 + 0.65 * highlight;

    vec3 color = vec3(1.0, 0.72, 0.12) * lighting;

    color += vec3(0.8, 0.8, 0.65)
           * pow(highlight, 16.0);

    return color;
}


// ------------------------------------------------------------
// One full scene sample. The wrapper optionally calls this four times.
// ------------------------------------------------------------
vec4 renderScene(vec2 fragmentCoord, vec2 lensSample)
{
    gComplexGraphCacheValid = 0;
    gFractalOrbitCacheValid = 0;
    gFractalOrbitCacheHasNormal = 0;
    gFractalOrbitCacheHasSmooth = 0;
    gPrimaryDepth = max(uMaxDistance, 1.0);
    gBufferPosition = vec4(0.0);
    gBufferNormal = vec4(0.0, 1.0, 0.0, 0.0);
    gBufferMaterial = vec4(-1.0, 0.0, 1.0, 0.0);
    gBufferAux = vec4(0.0, 1.0, 0.0, 0.0);
    // gl_FragCoord uses bottom-left-origin pixel coordinates.
    // uTileOrigin is the tile's offset in the full image.
    vec2 fullPixel = fragmentCoord + uTileOrigin;

    // Normalize against the FULL screenshot dimensions,
    // never the dimensions of the current tile.
    vec2 screen = 2.0 * (fullPixel / uResolution) - 1.0;

    // Preserve the output aspect ratio, then expand both image-plane axes by
    // the screenshot framing scale. The central live-window rectangle retains
    // its exact framing; pixels beyond it are genuine additional camera rays.
    screen.x *= uResolution.x / uResolution.y;
    screen *= max(uScreenshotFrameScale, 1e-6);
    // Radial distortion: negative values produce barrel distortion, positive
    // values pincushion distortion. The coefficient is deliberately modest.
    screen *= 1.0 + uLensDistortion * dot(screen, screen) * 0.18;

    float fovScale = tan(radians(uFov) * 0.5) / max(uCameraZoom, 1e-3);
    float orthographicScale = fovScale;
    vec4 rayOrigin = uCameraPosition;
    vec4 rayDirection = vec4(0.0, 0.0, 1.0, 0.0);

    if (uProjectionMode == 0) // Original rectilinear perspective: default
    {
        vec3 localDirection = normalize(vec3(
            screen.x * fovScale,
            screen.y * fovScale,
            1.0
        ));
        rayDirection = normalize(uRotation * vec4(localDirection, 0.0));
    }
    else if (uProjectionMode == 1) // Orthographic / parallel projection
    {
        vec4 pixelOffset = vec4(
            screen.x * orthographicScale,
            screen.y * orthographicScale,
            0.0,
            0.0
        );
        rayOrigin = uCameraPosition + uRotation * pixelOffset;
        rayDirection = normalize(uRotation * vec4(0.0, 0.0, 1.0, 0.0));
    }
    else if (uProjectionMode == 2) // Four-axis isometric-style parallel projection
    {
        // Direction (1,1,1,1) and two mutually orthogonal image-plane vectors.
        vec4 isoDirection = normalize(vec4(1.0, 1.0, 1.0, 1.0));
        vec4 isoRight = normalize(vec4(1.0, -1.0, 0.0, 0.0));
        vec4 isoUp = normalize(vec4(1.0, 1.0, -2.0, 0.0));
        vec4 pixelOffset = (isoRight * screen.x + isoUp * screen.y) * orthographicScale;
        rayDirection = normalize(uRotation * isoDirection);
        vec4 cameraForwardWorld = normalize(uRotation * vec4(0.0, 0.0, 1.0, 0.0));
        vec4 viewTarget = uCameraPosition + cameraForwardWorld * 3.0;
        rayOrigin = viewTarget - rayDirection * 3.0 + uRotation * pixelOffset;
    }
    else if (uProjectionMode == 3) // Oblique parallel projection
    {
        // Slant the projectors relative to the image plane (half-cavalier style).
        vec4 pixelOffset = vec4(
            screen.x * orthographicScale,
            screen.y * orthographicScale,
            0.0,
            0.0
        );
        rayDirection = normalize(uRotation * vec4(0.5, 0.0, 1.0, 0.0));
        vec4 cameraForwardWorld = normalize(uRotation * vec4(0.0, 0.0, 1.0, 0.0));
        vec4 viewTarget = uCameraPosition + cameraForwardWorld * 3.0;
        rayOrigin = viewTarget - rayDirection * 3.0 + uRotation * pixelOffset;
    }
    else if (uProjectionMode == 4) // Curvilinear / equidistant fisheye-style perspective
    {
        float radial = length(screen);
        float theta = min(radial * radians(uFov) * 0.5, 1.553343); // keep rays in the forward hemisphere
        vec2 radialDirection = radial > 1e-6 ? screen / radial : vec2(0.0);
        vec3 localDirection = vec3(
            radialDirection.x * sin(theta),
            radialDirection.y * sin(theta),
            cos(theta)
        );
        rayDirection = normalize(uRotation * vec4(localDirection, 0.0));
    }
    else if (uProjectionMode == 6) // Continuous perspective -> parallel -> reverse morph
    {
        // The parameter moves continuously through three camera-ray fields:
        // m=0 matches the original perspective mode, m=1 matches orthographic,
        // and m=2 matches the existing reverse-perspective approximation.
        // Smoothstep gives zero parameter velocity at the two transition points,
        // avoiding a visible kink when perspective becomes parallel and then reverse.
        float morph = clamp(uProjectionMorph, 0.0, 2.0);
        float parallelAmount = smoothstep(0.0, 1.0, morph);
        float reverseAmount = smoothstep(1.0, 2.0, morph);
        float convergenceDistance = max(2.0, 0.75 * uMaxDistance);
        float directionScale = (1.0 - parallelAmount) - reverseAmount / convergenceDistance;
        vec4 pixelOffset = vec4(
            screen.x * fovScale * parallelAmount,
            screen.y * fovScale * parallelAmount,
            0.0,
            0.0
        );
        vec3 localDirection = normalize(vec3(
            screen.x * fovScale * directionScale,
            screen.y * fovScale * directionScale,
            1.0
        ));
        rayOrigin = uCameraPosition + uRotation * pixelOffset;
        rayDirection = normalize(uRotation * vec4(localDirection, 0.0));
    }
    else // Reverse perspective: artistic converging-ray approximation
    {
        vec4 pixelOffset = vec4(
            screen.x * orthographicScale,
            screen.y * orthographicScale,
            0.0,
            0.0
        );
        // Rays converge toward a virtual point ahead of the scene. This reverses
        // the usual size/depth relationship over the useful portion of the view.
        float convergenceDistance = max(2.0, 0.75 * uMaxDistance);
        vec3 localDirection = normalize(vec3(
            -pixelOffset.x / convergenceDistance,
            -pixelOffset.y / convergenceDistance,
            1.0
        ));
        rayOrigin = uCameraPosition + uRotation * pixelOffset;
        rayDirection = normalize(uRotation * vec4(localDirection, 0.0));
    }

    // A one-pixel GPU probe reuses the exact primary ray marcher for safe
    // Shift-movement. It overrides the camera ray with the requested 4D move
    // direction and writes the first hit distance/material category.
    if (uMovementProbeEnabled != 0)
    {
        rayOrigin = uCameraPosition;
        rayDirection = normalize(uMovementProbeDirection);
    }
    else if (gGhostRayPass != 0 && uGhostOverlayEnabled != 0)
    {
        // The current view spans three camera-space axes. These extra rays
        // tilt toward either sign of its orthogonal fourth direction.
        vec4 missingDirection = normalize(uRotation * vec4(0.0,0.0,0.0,1.0));
        float ghostAngle = radians(uGhostOverlayAngle * gGhostRayAngleFraction);
        rayDirection = normalize(cos(ghostAngle) * rayDirection
            + float(gGhostRayPass) * sin(ghostAngle) * missingDirection);
    }

    // Calculate the light glow.
    float lightDepth = 0.0;
    vec3 lightColor = vec3(0.0);
    float lightSphereT = -1.0;
    if (uMovementProbeEnabled == 0)
    {
        lightColor = calculateLightGlow(rayOrigin, rayDirection, lightDepth);
        lightSphereT = intersectLightSphere(rayOrigin, rayDirection);
    }

    // Intersect the ray with the clipping sphere.
    float tStart;
    float tEnd;

    float primaryFloorT = (uMovementProbeEnabled == 0) ? floorIntersectionT(rayOrigin, rayDirection) : -1.0;
    if (!intersectClipSphere(
        rayOrigin, rayDirection, tStart, tEnd
    ))
    {
        if (uMovementProbeEnabled == 0 && primaryFloorT >= 0.0 && (lightSphereT < 0.0 || primaryFloorT < lightSphereT))
        {
            gPrimaryDepth = primaryFloorT;
            vec4 floorPoint = rayOrigin + rayDirection * primaryFloorT;
            if (uGBufferPass != 0)
            {
                gBufferPosition = floorPoint;
                vec4 floorNormal = vec4(0.0, 1.0, 0.0, 0.0);
                gBufferNormal = floorNormal;
                gBufferMaterial = vec4(-2.0, clamp(uFloorRoughness, 0.0, 1.0), float(uFloorMaterialMode), 0.0);
                // Shadow visibility is resolved by the independent shadow pass.
                gBufferAux = vec4(uFloorReflectionStrength, 1.0, 0.0, 0.0);
                return vec4(uFloorColor, 1.0);
            }
            if (uGBufferPass == 0)
                if (uGBufferPass == 0)
            return vec4(shadeFloor(floorPoint, rayDirection, uFloorRoughness), 1.0);
        return vec4(uFloorColor, 1.0);
            return vec4(uFloorColor, 1.0);
        }
        gBufferMaterial = vec4(-1.0, 0.0, 1.0, 0.0);
        return vec4(backgroundColor(screen) + lightColor, 1.0);
    }
    if (!clipRayByDivider(rayOrigin, rayDirection, tStart, tEnd))
    {
        if (uMovementProbeEnabled == 0 && primaryFloorT >= 0.0
            && (lightSphereT < 0.0 || primaryFloorT < lightSphereT))
        {
            gPrimaryDepth = primaryFloorT;
            vec4 floorPoint = rayOrigin + rayDirection * primaryFloorT;
            if (uGBufferPass != 0)
            {
                gBufferPosition = floorPoint;
                vec4 floorNormal = vec4(0.0, 1.0, 0.0, 0.0);
                gBufferNormal = floorNormal;
                gBufferMaterial = vec4(-2.0, clamp(uFloorRoughness, 0.0, 1.0), float(uFloorMaterialMode), 0.0);
                // Shadow visibility is resolved by the independent shadow pass.
                gBufferAux = vec4(uFloorReflectionStrength, 1.0, 0.0, 0.0);
                return vec4(uFloorColor, 1.0);
            }
            if (uGBufferPass == 0)
                if (uGBufferPass == 0)
            return vec4(shadeFloor(floorPoint, rayDirection, uFloorRoughness), 1.0);
        return vec4(uFloorColor, 1.0);
            return vec4(uFloorColor, 1.0);
        }
        gBufferMaterial = vec4(-1.0, 0.0, 1.0, 0.0);
        return vec4(backgroundColor(screen) + lightColor, 1.0);
    }
    if (uObjectMode == 0 && uPreviewLengthScale < 0.999)
        tEnd = tStart + (tEnd - tStart) * clamp(uPreviewLengthScale, 0.05, 1.0);

    // Test objects use distance-field intersection and never execute the fractal
    // recurrence. Fractal mode preserves the existing escape-time marcher.
    float t = tStart;
    bool hit = false;
    vec4 hitPoint = vec4(0.0);
    int hitSceneObjectIndex = -1;
    vec4 mengerHitNormal = vec4(0.0, 1.0, 0.0, 0.0);

    // Ghost mode integrates an unlit tint from escaped points along only the
    // primary fractal ray. Its samples never invoke shadow, reflection, or
    // refraction code. Other color modes leave these accumulators at zero.
    float ghostDensityIntegral = 0.0;
    float ghostWeightedSignal = 0.0;
    float ghostPeakSignal = 0.0;
    int ghostPeakIteration = -1;

    if (uObjectMode == 4)
    {
        float mengerHitT;
        if (traceMengerBoundary(rayOrigin, rayDirection, tStart, tEnd, mengerHitT, mengerHitNormal))
        {
            hit = true;
            t = mengerHitT;
            hitPoint = rayOrigin + rayDirection * t;
        }
    }
    else if (uObjectMode != 0)
    {
        float hitTolerance = 0.0015;
        for (int step = 0; step < uMaxSteps; ++step)
        {
            if (t > tEnd)
                break;
            vec4 p = rayOrigin + t * rayDirection;
            float field = geometrySignedDistance(p);
            if (abs(field) <= hitTolerance)
            {
                hit = true;
                hitPoint = p;
                if (uObjectMode == 5) hitSceneObjectIndex = closestSceneObjectIndex(p);
                break;
            }
            // SDF stepping skips most of empty space; the conservative multiplier
            // and maximum step avoid tunnelling through thin boundary shells.
            if (uObjectMode == 6)
                t += clamp(abs(field) * 0.62, 0.0008, 0.075);
            else
                t += clamp(abs(field) * 0.82, 0.0015, 0.18);
        }
    }
    else
    {
        for (int step = 0; step < uMaxSteps; ++step)
        {
            if (t > tEnd)
                break;

            vec4 p = rayOrigin + t * rayDirection;
            float estimatedDistance = 0.0;
            mat4 marchOrbitDerivative = mat4(0.0);
            vec4 marchOrbitState = vec4(0.0);
            bool marchOrbitJacobianValid = false;
            int result = (uDistanceEstimationEnabled != 0)
                ? testFractalWithDistance(p, uMaxIteration, estimatedDistance,
                    marchOrbitDerivative, marchOrbitState, marchOrbitJacobianValid)
                : testFractal(p);

            float deHitThreshold = max(uDistanceEstimationHitThreshold, 1e-5);
            bool distanceSurfaceHit = (uDistanceEstimationEnabled != 0)
                && estimatedDistance > 0.0
                && !isnan(estimatedDistance) && !isinf(estimatedDistance)
                && estimatedDistance <= deHitThreshold;

            if (result == -1 || distanceSurfaceHit)
            {
                // A bounded orbit is an exact inside classification for this
                // finite test. With DE enabled, an escaped point whose estimated
                // boundary distance is below the configured base step is also
                // accepted as a near-surface hit, avoiding endless tiny advances.
                if (uDistanceEstimationEnabled != 0 && marchOrbitJacobianValid)
                    cacheFractalNormalFromJacobian(p, marchOrbitState, marchOrbitDerivative);
                hit = true;
                hitPoint = p;
                break;
            }

            // Keep the legacy escape-count step when DE is disabled. For the
            // default complex-pair fractal, the analytic derivative gives the
            // gradient norm of |z_n| in all four real input dimensions. The
            // escape-time DE is therefore a useful local boundary-distance
            // approximation (not a certified global SDF). Advance by 90% of it,
            // with only an upper cap and no minimum that could exceed the DE.
            float stepSize = max(uStepSize, 1.0 / (float(result) + 75.0));
            if (uDistanceEstimationEnabled != 0
                && estimatedDistance > 0.0
                && !isnan(estimatedDistance) && !isinf(estimatedDistance))
            {
                // DE stepping is never scaled by the adaptive preview multiplier.
                // The safety cap may shorten this step, but can never enlarge it
                // beyond 90% of the current distance estimate.
                float deCandidateStep = estimatedDistance * 0.90;
                float deSafetyCap = max(1e-7, min(0.35, max(uStepSize, uMaxDistance * 0.10)));
                stepSize = min(deCandidateStep, deSafetyCap);
            }

            // Mid-segment guard: orbit distance estimates can overestimate the
            // gap to intricate fractal surfaces. For long proposed advances, test
            // the segment midpoint too and use the shorter of the two estimates.
            // This guard also runs when adaptive DE stepping is disabled, so a
            // legacy escape-count step cannot blindly skip a nearby thin surface.
            float proposedStep = (uDistanceEstimationEnabled != 0)
                ? stepSize
                : stepSize * max(uPreviewStepScale, 1.0);
            if (proposedStep > max(0.02, uStepSize * 4.0))
            {
                // Classification-only midpoint guard: the primary point already
                // paid for its derivative-based DE. Recomputing a 4D derivative
                // matrix at this second point doubled expensive orbit work merely
                // to check whether the segment crossed the set. The midpoint test
                // now uses the cheaper recurrence and still catches interior hits.
                vec4 midpoint = p + rayDirection * (0.5 * proposedStep);
                int midpointResult = testFractal(midpoint);
                if (midpointResult < 0)
                {
                    hit = true;
                    hitPoint = midpoint;
                    t += 0.5 * proposedStep;
                    break;
                }
            }

            if (uColorMode == 2)
            {
                // A saturating rational mapping gives useful contrast across
                // low counts without a logarithm in this per-step hot loop.
                float iterationValue = float(result) + 1.0;
                float iterationSignal = iterationValue / (iterationValue + 32.0);
                // Cubic density keeps distant/lower iterations faint; integrate
                // over physical ray distance so opacity is less step-size dependent.
                float density = iterationSignal * iterationSignal * iterationSignal;
                float segmentWeight = density * max(stepSize, 0.0);
                ghostDensityIntegral += segmentWeight;
                ghostWeightedSignal += iterationSignal * segmentWeight;
                if (result > ghostPeakIteration)
                {
                    ghostPeakIteration = result;
                    ghostPeakSignal = iterationSignal;
                }
            }
            t += proposedStep;
        }
    }

    // Floor intersections are independent of the clipping sphere; if the ray
    // reaches the floor before any scene surface or the light sphere, shade it.
    if (uMovementProbeEnabled == 0 && primaryFloorT >= 0.0 && (!hit || primaryFloorT < t)
        && (lightSphereT < 0.0 || primaryFloorT < lightSphereT))
    {
        gPrimaryDepth = primaryFloorT;
        vec4 floorPoint = rayOrigin + rayDirection * primaryFloorT;
        if (uGBufferPass != 0)
        {
            gBufferPosition = floorPoint;
            vec4 floorNormal = vec4(0.0, 1.0, 0.0, 0.0);
            gBufferNormal = floorNormal;
            gBufferMaterial = vec4(-2.0, clamp(uFloorRoughness, 0.0, 1.0), float(uFloorMaterialMode), 0.0);
            // Shadow visibility is resolved by the independent shadow pass.
            gBufferAux = vec4(uFloorReflectionStrength, 1.0, 0.0, 0.0);
            return vec4(uFloorColor, 1.0);
        }
        if (uGBufferPass == 0)
            return vec4(shadeFloor(floorPoint, rayDirection, uFloorRoughness), 1.0);
        return vec4(uFloorColor, 1.0);
    }


    // Draw the light sphere if it is in front of the fractal.
    if (
        uMovementProbeEnabled == 0
        && lightSphereT >= 0.0
        && lightSphereT <= uMaxDistance
        && (!hit || lightSphereT < t)
    )
    {
        vec4 spherePoint =
            rayOrigin + lightSphereT * rayDirection;

        gPrimaryDepth = lightSphereT;
        if (uGBufferPass != 0)
        {
            gBufferPosition = spherePoint;
            gBufferNormal = normalize(spherePoint - uLightPosition);
            gBufferMaterial = vec4(-3.0, 0.0, 1.0, 0.0);
            gBufferAux = vec4(0.0, 1.0, 0.0, 0.0);
        }
        return vec4(shadeLightSphere(spherePoint), 1.0);
    }

    if (!hit)
    {
        gPrimaryDepth = max(uMaxDistance, tEnd);
        vec3 missColor = backgroundColor(screen) + lightColor;
        if (uObjectMode == 0 && uColorMode == 2 && ghostPeakIteration >= 0)
        {
            float meanSignal = ghostWeightedSignal / max(ghostDensityIntegral, 1e-6);
            float raySignal = mix(meanSignal, ghostPeakSignal, 0.72);
            vec3 ghostTint = ghostEscapePalette(raySignal);
            float ghostOpacity = min(0.36, 1.125 - exp(-0.15 * ghostDensityIntegral));
            // The ghost is an unlit volume tint: no normal, shadows, highlights,
            // metallic shading, reflections, or refraction are applied to it.
            missColor = mix(missColor, ghostTint, ghostOpacity);
        }
        gBufferMaterial = vec4(-1.0, 0.0, 1.0, 0.0);
        return vec4(missColor, 1.0);
    }

    gPrimaryDepth = max(t, 0.0);
    if (uMovementProbeEnabled != 0)
    {
        gBufferMaterial = vec4(0.0, 0.0, 1.0, 0.0);
        return vec4(0.0);
    }

    // One orbit/Jacobian evaluation supplies both the 4D surface normal and
    // smooth escape coloring. The result is reused below by estimateNormal()
    // and every smoothOrbitValue() request for this exact hit position.
    if (uObjectMode == 0)
    {
        bool diagnosticNormalPalette = (uColorMode != 1 && uPaletteStyle == 7);
        bool needOrbitNormal = (uEnableNormalEstimation != 0 || diagnosticNormalPalette);
        // Distance/normal palettes do not consume the smooth orbit signal. Skip
        // its extra orbit analysis unless the selected color mode actually uses it.
        bool needOrbitSmooth = (uSmoothEscapeColoring != 0 && uColorMode != 2
                                && (uColorMode == 1 || uPaletteStyle < 7));
        if (needOrbitNormal || needOrbitSmooth)
            cacheFractalOrbitData(hitPoint, needOrbitNormal, needOrbitSmooth);
    }

    bool needAccurateNormal = (uEnableNormalEstimation != 0
                               || (uColorMode != 1 && uPaletteStyle == 7)
                               // Deferred reflections require a real 4D surface normal
                               // even when the optional beauty-normal setting is off.
                               || uGBufferPass != 0);
    vec4 normal = (uObjectMode == 4)
        ? normalize(mengerHitNormal)
        : (needAccurateNormal
            ? -estimateNormal(hitPoint)
            : vec4(0.0, 1.0, 0.0, 0.0));

    // --------------------------------------------------------
    // Surface coloring. Uniform mode branches keep inactive options from paying
    // for their trigonometry or recurrence work on this pixel.
    // --------------------------------------------------------
    vec3 color;
    float radialDetail = 1.0;
    if (uObjectMode == 0)
    {
        radialDetail = (uColorMode != 1 && uPaletteStyle >= 7)
            ? 1.0
            : (0.88 + 0.12 * cos(12.0 * length(hitPoint.xy) * uDetailScale));
        if (uColorMode != 1 && uPaletteStyle == 7)
        {
            // RGB carries the xyz normal components; the fourth component is
            // folded into all channels because a 4D vector cannot be represented
            // losslessly by three display channels.
            color = clamp(0.5 + 0.5 * (normal.xyz + vec3(normal.w) * 0.5773503),
                          vec3(0.0), vec3(1.0));
        }
        else if (uColorMode != 1 && uPaletteStyle == 8)
        {
            color = scalarDistancePalette(length(hitPoint - uPalettePoint));
        }
        else if (uColorMode != 1 && uPaletteStyle == 9)
        {
            // t is the actual primary-ray travel distance to this hit, not
            // Euclidean distance from the camera plane or a screen-space depth.
            color = scalarDistancePalette(t);
        }
        else if (uColorMode == 1)
        {
            // Monochrome avoids palette angles/sines. Smooth orbit coloring remains
            // available as an independent luminance signal.
            if (uSmoothEscapeColoring != 0)
            {
                float orbitValue = smoothOrbitValue(hitPoint);
                float smoothBand = 0.5 + 0.5 * sin(orbitValue * uSmoothColorScale * 2.0);
                color = uMonoColor * smoothBand;
            }
            else
            {
                float cRadius = length(hitPoint.zw);
                float band = 0.5 + 0.5 * sin(4.0 * cRadius * uDetailScale);
                color = uMonoColor * (0.92 + 0.08 * band);
            }
        }
        else
        {
            float zAngle = atan(hitPoint.y, hitPoint.x);
            float cAngle = atan(hitPoint.w, hitPoint.z);
            float cRadius = length(hitPoint.zw);
            float orbitForPalette = (uSmoothEscapeColoring != 0) ? smoothOrbitValue(hitPoint) : 0.0;
            vec3 paletteColor = artisticFractalPalette(zAngle, cAngle, cRadius, orbitForPalette);
            color = paletteColor;

            if (uSmoothEscapeColoring != 0 && uColorMode != 2)
            {
                float orbitValue = smoothOrbitValue(hitPoint);
                float smoothBand = 0.5 + 0.5 * sin(orbitValue * uSmoothColorScale * 2.0);
                vec3 smoothPalette = mix(vec3(0.04, 0.08, 0.22), vec3(0.98, 0.40, 0.12), smoothBand);
                smoothPalette = mix(smoothPalette, vec3(0.18, 0.85, 0.95),
                    0.5 + 0.5 * sin(orbitValue * uSmoothColorScale * 0.63 + 1.2));
                color = mix(paletteColor, smoothPalette, 0.78);
            }
        }
    }
    else
    {
        // Function graphs are colored by the actual complex output f(z), not by
        // a generic geometry stripe. Complex mode encodes phase and magnitude;
        // absolute-value mode maps |f(z)| through the scalar distance palette.
        if (uObjectMode == 6)
        {
            color = (uColorMode == 1) ? uMonoColor : complexGraphPalette(hitPoint);
            radialDetail = 1.0;
        }
        // Cheap object-identification stripes for ordinary primitive scenes.
        float geometryPattern = 0.5 + 0.5 * sin(dot(hitPoint, vec4(6.0, 4.5, 3.5, 5.2)));
        if (uObjectMode == 6)
        {
            // Preserve the complex-function palette selected above.
        }
        else if (uObjectMode == 5 && hitSceneObjectIndex >= 0)
            color = sceneObjectTint(hitSceneObjectIndex) * (0.72 + 0.28 * geometryPattern);
        else
            color = mix(uMonoColor * 0.45 + vec3(0.10, 0.13, 0.18),
                        uMonoColor, 0.30 + 0.45 * geometryPattern);
        if (uObjectMode != 6) radialDetail = 0.96 + 0.04 * geometryPattern;
        if (uColorMode == 1 && uObjectMode != 6 && !(uObjectMode == 5 && hitSceneObjectIndex >= 0))
            color = uMonoColor * (0.92 + 0.08 * geometryPattern);
    }

    if (!(uObjectMode == 0 && uPaletteStyle >= 7))
        color *= exp(-0.10 * t);
    color *= radialDetail;

    // --------------------------------------------------------
    // Four-dimensional lighting
    // --------------------------------------------------------

    // Resolve the primary hit's material. Global mode preserves old scenes; an
    // explicit per-object mode overrides every relevant optical parameter.
    int surfaceMaterialMode = uMaterialMode;
    float surfaceRoughness = uMaterialRoughness;
    float surfaceIor = uMaterialIor;
    float surfaceTransmission = uMaterialTransmission;
    float surfaceReflectionStrength = uMetallicReflectionStrength;
    vec3 surfaceTint = uMonoColor;
    if (uObjectMode == 5 && hitSceneObjectIndex >= 0)
    {
        surfaceTint = sceneObjectTint(hitSceneObjectIndex);
    }
    if (uObjectMode == 5 && hitSceneObjectIndex >= 0)
    {
        vec4 objectMaterial = uSceneObjectMaterial[hitSceneObjectIndex];
        int objectMode = int(round(objectMaterial.x));
        if (objectMode >= 0)
        {
            surfaceMaterialMode = objectMode;
            surfaceRoughness = clamp(objectMaterial.y, 0.0, 1.0);
            surfaceIor = max(objectMaterial.z, 1.001);
            surfaceTransmission = clamp(objectMaterial.w, 0.0, 1.0);
            surfaceReflectionStrength = clamp(uSceneObjectTintStrength[hitSceneObjectIndex].w, 0.0, 3.0);
        }
    }

    // Keep the current hit available to the optional 4D ghost-ray overlay in
    // both deferred and legacy-forward rendering paths.
    gBufferPosition = hitPoint;
    gBufferNormal = normalize(normal);
    gBufferMaterial = vec4(float(surfaceMaterialMode), clamp(surfaceRoughness, 0.0, 1.0),
                           max(surfaceIor, 1.001), clamp(surfaceTransmission, 0.0, 1.0));
    gBufferAux = vec4(clamp(surfaceReflectionStrength, 0.0, 3.0), 1.0, 0.0, 0.0);

    // In G-buffer mode this pass stops after primary-hit geometry/material data.
    // Shadow visibility is cached in the auxiliary attachment for deferred lighting.
    if (uGBufferPass != 0)
    {
        // Shadow rays are intentionally absent from the primary geometry pass.
        // The independent shadow pass evaluates this hit after the G-buffer is complete.
        vec3 primaryAlbedo = color;
        if (uObjectMode == 0 && uColorMode == 2 && ghostPeakIteration >= 0)
        {
            float meanSignal = ghostWeightedSignal / max(ghostDensityIntegral, 1e-6);
            float raySignal = mix(meanSignal, ghostPeakSignal, 0.72);
            vec3 ghostTint = ghostEscapePalette(raySignal);
            float ghostOpacity = min(0.36, 1.0 - exp(-0.85 * ghostDensityIntegral));
            primaryAlbedo = mix(primaryAlbedo, ghostTint, ghostOpacity);
        }
        primaryAlbedo += 0.025 * lightColor;
        int gBufferMaterialMode = surfaceMaterialMode;
        if (gBufferMaterialMode == 0 && uMetallicEnabled != 0 && surfaceReflectionStrength > 0.001)
            gBufferMaterialMode = 1;
        gBufferPosition = hitPoint;
        gBufferNormal = normalize(normal);
        gBufferMaterial = vec4(float(gBufferMaterialMode), clamp(surfaceRoughness, 0.0, 1.0),
                               max(surfaceIor, 1.001), clamp(surfaceTransmission, 0.0, 1.0));
        gBufferAux = vec4(clamp(surfaceReflectionStrength, 0.0, 3.0), 1.0, 0.0, 0.0);
        return vec4(primaryAlbedo, 1.0);
    }

    vec4 toLight = uLightPosition - hitPoint;
    float lightDistance = length(toLight);

    vec4 lightDir = toLight / max(lightDistance, 1e-5);

    float diffuse = max(dot(normal, lightDir), 0.0);
    if (uDividerEnabled != 0 && dividerSignedDistance(uLightPosition) < 0.0) diffuse = 0.0;

    float visibility = 1.0;

    if (diffuse > 0.0 && uEnableShadows != 0)
        visibility = shadowVisibility(hitPoint, normal);

    float ambient = 0.18;
    float lighting = ambient + 0.82 * diffuse * visibility;

    float attenuation =
        1.0 / (1.0 + 0.04 * lightDistance * lightDistance);

    vec3 unlitSurfaceColor = color;
    color *= lighting * attenuation;
    // A small emissive floor is independent of direct light and shadow visibility,
    // so surfaces remain readable when the light is distant or fully occluded.
    color += unlitSurfaceColor * uSurfaceGlow;

    // Material shading uses a procedural studio environment (not inter-surface
    // reflections). Glass additionally traces one bounded secondary refracted
    // path to the far-side surface before sampling the environment beyond it.
    if (surfaceMaterialMode != 0)
    {
        vec4 viewDir = normalize(-rayDirection);
        vec4 reflectionNormal = normalize(normal);
        if (dot(reflectionNormal, viewDir) < 0.0)
            reflectionNormal = -reflectionNormal;

        float nDotV = clamp(dot(reflectionNormal, viewDir), 0.0, 1.0);
        float nDotL = max(dot(reflectionNormal, lightDir), 0.0);
        vec4 halfSum = lightDir + viewDir;
        float halfLengthSquared = dot(halfSum, halfSum);
        float specular = 0.0;
        if (nDotL > 0.0 && halfLengthSquared > 1e-8)
        {
            vec4 halfVector = halfSum * inversesqrt(halfLengthSquared);
            float nDotH = max(dot(reflectionNormal, halfVector), 0.0);
            float roughGloss = mix(96.0, 5.0, clamp(surfaceRoughness, 0.0, 1.0));
            specular = pow(nDotH, roughGloss);
        }

        vec4 reflectedDirection = normalize(reflect(rayDirection, reflectionNormal));
        float roughness = clamp(surfaceRoughness, 0.0, 1.0);
        vec3 environment = sampleEnvironmentNoFloor(
            hitPoint + reflectionNormal * 0.004 + reflectedDirection * 0.003,
            reflectedDirection, roughness);
        if (uObjectMode == 0 && surfaceMaterialMode != 0)
        {
            vec3 fractalReflection;
            if (traceFractalForFloorReflection(
                    hitPoint + reflectionNormal * 0.004 + reflectedDirection * 0.003,
                    reflectedDirection, uMaxDistance, fractalReflection))
                environment = fractalReflection;
        }
        if ((uObjectMode == 1 || uObjectMode == 2 || uObjectMode == 3 || uObjectMode == 6)
            && surfaceMaterialMode != 0 && surfaceMaterialMode != 3)
        {
            environment = tracePrimitiveReflectionPath(
                hitPoint + reflectionNormal * 0.006 + reflectedDirection * 0.004,
                reflectedDirection, roughness, uMaxOpticalBounces);
        }
        bool multiSceneOptics = (uObjectMode == 5 && uMultiBounceEnabled != 0)
                             || (uObjectMode == 4 && uMultiBounceEnabled != 0);
        if (multiSceneOptics)
        {
            vec4 secondaryOrigin = hitPoint + reflectionNormal * 0.012 + reflectedDirection * 0.004;
            if (uMultiBounceEnabled != 0 && surfaceMaterialMode != 3)
            {
                // REFLECTION_VARIANT_CALL_BEGIN
                environment = traceMultiSceneReflectionPath(
                    secondaryOrigin, reflectedDirection, roughness, uMaxOpticalBounces
                );
                // REFLECTION_VARIANT_CALL_END
            }
            else if (uObjectMode == 5)
            {
                float secondaryTravel;
                vec4 secondaryPoint;
                int secondaryObject;
                if (traceSimpleSceneRay(secondaryOrigin, reflectedDirection,
                                        min(uMaxDistance, 2.0 * currentClipRadius()), 192,
                                        secondaryTravel, secondaryPoint, secondaryObject))
                {
                    vec4 secondaryNormal = -estimateNormal(secondaryPoint);
                    if (dot(secondaryNormal, -reflectedDirection) < 0.0) secondaryNormal = -secondaryNormal;
                    vec4 secondaryToLight = normalize(uLightPosition - secondaryPoint);
                    float secondaryDiffuse = max(dot(secondaryNormal, secondaryToLight), 0.0);
                    vec3 secondaryBase = sceneObjectTint(secondaryObject);
                    vec3 secondaryShade = secondaryBase * (0.20 + 0.80 * secondaryDiffuse);
                    vec3 secondaryEnv = sampleStudioEnvironment(reflect(reflectedDirection, secondaryNormal), roughness);
                    environment = mix(environment, secondaryShade + secondaryEnv * 0.22, 0.88);
                }
            }
        }

        // Menger has a legacy single-secondary-hit reflection path. Use it only
        // when the iterative multi-bounce path is disabled.
        if (uObjectMode == 4 && uMultiBounceEnabled == 0)
        {
            float secondaryT;
            vec4 secondaryNormal;
            float mengerLeaf = (2.0 * max(uGeometryRadius, 0.15)) / pow(3.0, float(clamp(uMengerIterations, 1, 7)));
            float mengerOffset = max(1e-6, min(0.008, mengerLeaf * 0.08));
            vec4 secondaryOrigin = hitPoint + reflectionNormal * mengerOffset;
            if (traceMengerBoundary(secondaryOrigin, reflectedDirection,
                                    0.0, 4.0 * max(uGeometryRadius, 0.15), secondaryT, secondaryNormal))
            {
                vec3 mengerTint = vec3(0.78, 0.84, 0.94);
                vec4 secondaryMengerPoint = secondaryOrigin + reflectedDirection * secondaryT;
                float secondaryLight = max(dot(secondaryNormal, normalize(uLightPosition - secondaryMengerPoint)), 0.0);
                environment = mix(environment, mengerTint * (0.22 + 0.78 * secondaryLight), 0.82);
            }
        }

        float ior = max(surfaceIor, 1.001);
        float f0 = pow((ior - 1.0) / (ior + 1.0), 2.0);
        float fresnel = f0 + (1.0 - f0) * pow(1.0 - nDotV, 5.0);
        float reflectionAmount = clamp(surfaceReflectionStrength, 0.0, 3.0);
        vec3 environmentTint = surfaceTint;
        if (surfaceMaterialMode == 1) // Metallic
        {
            environmentTint = mix(vec3(0.92, 0.95, 1.0), surfaceTint, 0.78);
            color = mix(color, environment * environmentTint * reflectionAmount,
                clamp((0.28 + 0.55 * fresnel) * reflectionAmount, 0.0, 0.96));
            color += environmentTint * specular * reflectionAmount * 1.3;
        }
        else if (surfaceMaterialMode == 2) // Dielectric clearcoat
        {
            color = mix(color, environment, clamp(fresnel * reflectionAmount, 0.0, 0.90));
            color += vec3(1.0) * specular * mix(0.15, 0.65, 1.0 - roughness) * reflectionAmount;
        }
        else if (surfaceMaterialMode == 3) // Refractive glass with a bounded far-side secondary path
        {
            vec3 surfaceFallback = color * mix(vec3(1.0), surfaceTint, 0.22);
            surfaceFallback *= mix(0.72, 1.0, clamp(surfaceTransmission, 0.0, 1.0));
            float pathFound = 0.0;
            vec3 throughGlass = traceGlassTransmission(
                hitPoint, rayDirection, normal, ior, roughness, surfaceTransmission, surfaceTint, pathFound
            );
            vec3 transmitted = mix(surfaceFallback, throughGlass, pathFound);
            // Fresnel at the near interface blends the transmitted far-side
            // environment with the near-side reflection. Transmission tint and
            // a distance-based absorption term are applied in the path helper.
            float glassReflectionAmount = clamp(surfaceReflectionStrength / 3.0, 0.0, 1.0);
            float glassReflectionWeight = glassReflectionAmount * mix(fresnel, 0.92, glassReflectionAmount);
            color = mix(transmitted, environment, clamp(glassReflectionWeight, 0.0, 0.92));
            color += environment * vec3(0.25, 0.32, 0.42) * specular * (1.0 - roughness) * glassReflectionAmount;
        }
        else if (surfaceMaterialMode == 4) // Mirror / chrome
        {
            vec3 mirrorColor = environment * environmentTint;
            // Keep a small amount of the underlying fractal at high roughness.
            float mirrorAmount = clamp(surfaceReflectionStrength / 3.0, 0.0, 1.0);
            color = mix(color, mirrorColor, mirrorAmount);
            color += environmentTint * specular * reflectionAmount * 0.35;
        }
        else
        {
            color += vec3(1.0) * specular * reflectionAmount * 0.35;
        }
    }
    else if (uMetallicEnabled != 0 && surfaceReflectionStrength > 0.0)
    {
        // Backwards compatibility for legacy metallic toggle/profile files.
        color += uMonoColor * pow(max(dot(normal, lightDir), 0.0), uMetallicGlossiness)
            * surfaceReflectionStrength * 0.2;
    }

    // Preserve the subtle glow contribution on the fractal.
    color += 0.025 * lightColor;

    if (uObjectMode == 0 && uColorMode == 2 && ghostPeakIteration >= 0)
    {
        float meanSignal = ghostWeightedSignal / max(ghostDensityIntegral, 1e-6);
        // Highest escape iteration tints the whole ray; the distance-integrated
        // lower iterations supply the faint volumetric ghost body.
        float raySignal = mix(meanSignal, ghostPeakSignal, 0.72);
        vec3 ghostTint = ghostEscapePalette(raySignal);
        float ghostOpacity = min(0.36, 1.0 - exp(-0.85 * ghostDensityIntegral));
        color = mix(color, ghostTint, ghostOpacity);
    }

    color = applySceneAxisOverlay(hitPoint, color);
    return vec4(color, 1.0);
}

float cameraHash(vec2 p)
{
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

vec2 diskLensSample(int index, int count, vec2 pixel)
{
    // Deterministic low-discrepancy disk sequence with per-pixel rotation.
    float fi = float(index);
    float countF = max(float(count), 1.0);
    float radius = sqrt((fi + 0.5) / countF);
    float angle = fi * 2.39996323 + cameraHash(pixel) * 6.28318530718;
    return radius * vec2(cos(angle), sin(angle));
}

vec4 renderCameraSample(vec2 fragmentCoord, vec2 lensSample)
{
    vec4 center = renderScene(fragmentCoord, lensSample);
    float centerDepth = gPrimaryDepth;
    center.a = centerDepth;
    if (uChromaticAberration <= 1e-6)
        return center;

    // Chromatic aberration remains ray-based; DOF is now a separate camera pass.
    vec2 fullPixel = fragmentCoord + uTileOrigin;
    vec2 radialPixels = (fullPixel / uResolution - 0.5) * uResolution;
    float radius = length(radialPixels);
    vec2 shift = radius > 1e-6
        ? radialPixels / radius * uChromaticAberration * min(uResolution.x, uResolution.y)
        : vec2(0.0);
    vec4 redSample = renderScene(fragmentCoord + shift, lensSample);
    vec4 blueSample = renderScene(fragmentCoord - shift, lensSample);
    center.rgb = vec3(redSample.r, center.g, blueSample.b);
    center.a = centerDepth;
    return center;
}


vec3 blendMissingDirectionGhosts(vec2 pixel, vec3 primaryColor, float primaryDepth, vec4 primaryMaterial)
{
    if (uGhostOverlayEnabled == 0 || uMovementProbeEnabled != 0) return primaryColor;
    vec4 savedPosition = gBufferPosition;
    vec4 savedNormal = gBufferNormal;
    vec4 savedMaterial = gBufferMaterial;
    vec4 savedAux = gBufferAux;
    float savedDepth = gPrimaryDepth;
    vec3 ghostColorSum = vec3(0.0);
    float alphaSum = 0.0;
    int rayCount = clamp(uGhostOverlayRayCount, 1, 32);
    for (int signIndex=0; signIndex<2; ++signIndex)
    {
        gGhostRayPass = (signIndex == 0) ? 1 : -1;
        for (int rayIndex=1; rayIndex<=8; ++rayIndex)
        {
            if (rayIndex > rayCount) break;
            // For N rays, sample N evenly spaced angles: 1/N, 2/N, ..., N/N.
            gGhostRayAngleFraction = float(rayIndex) / float(rayCount);
            vec3 ghostColor = renderScene(pixel, vec2(0.0)).rgb;
            vec4 ghostPosition = gBufferPosition;
            vec4 ghostMaterial = gBufferMaterial;
            bool ghostHit = (ghostMaterial.x == -2.0 || ghostMaterial.x >= 0.0);
            if (ghostHit)
            {
                float separation = length(ghostPosition-savedPosition);
                bool primaryHit = (primaryMaterial.x == -2.0 || primaryMaterial.x >= 0.0);
                float alpha = !primaryHit
                    ? 0.22*uGhostOverlayStrength
                    : uGhostOverlayStrength*exp(-0.72*separation);
                // Normalize by the number of samples so increasing ray count
                // adds coverage without simply multiplying total opacity.
                alpha = clamp(alpha / float(rayCount),0.0,0.38);
                ghostColorSum += ghostColor*alpha;
                alphaSum += alpha;
            }
        }
    }
    gGhostRayPass = 0;
    gGhostRayAngleFraction = 1.0;
    gBufferPosition = savedPosition;
    gBufferNormal = savedNormal;
    gBufferMaterial = savedMaterial;
    gBufferAux = savedAux;
    gPrimaryDepth = savedDepth;
    if (alphaSum <= 1e-6) return primaryColor;
    vec3 ghostColor = ghostColorSum/alphaSum;
    float blend = min(alphaSum,0.48);
    return mix(primaryColor,ghostColor,blend);
}

vec4 applyCameraPostEffects(vec4 inputColor, vec2 fragmentCoord)
{
    vec3 color = max(inputColor.rgb, vec3(0.0));
    color *= exp2(uExposureEV);

    float luminance = dot(color, vec3(0.2126, 0.7152, 0.0722));
    color = mix(vec3(luminance), color, uCameraSaturation);
    color = max((color - vec3(0.18)) * uCameraContrast + vec3(0.18), vec3(0.0));

    if (uToneMapping == 1) // Reinhard
        color = color / (vec3(1.0) + color);
    else if (uToneMapping == 2) // ACES-inspired fitted curve
        color = clamp((color * (2.51 * color + 0.03)) /
                      (color * (2.43 * color + 0.59) + 0.14), 0.0, 1.0);

    if (uLensVignette > 1e-6)
    {
        vec2 uv = (fragmentCoord + uTileOrigin) / uResolution;
        vec2 screen = (uv * 2.0 - 1.0) * vec2(uResolution.x / uResolution.y, 1.0);
        float cornerRadius = length(screen) / max(length(vec2(uResolution.x / uResolution.y, 1.0)), 1e-5);
        float edge = smoothstep(0.25, 1.0, cornerRadius);
        color *= 1.0 - uLensVignette * edge;
    }
    return vec4(color, inputColor.a);
}

void main()
{
    vec2 pixel = gl_FragCoord.xy;
    if (uMovementProbeEnabled != 0)
    {
        renderScene(vec2(0.5), vec2(0.0));
        // R = distance along the requested movement ray; G = material class.
        // Fractal surfaces use non-negative material classes, while floor,
        // light and background use negative sentinel values.
        FragColor = vec4(gPrimaryDepth, gBufferMaterial.x, 0.0, 1.0);
        GBufferPositionOutput = gBufferPosition;
        GBufferNormalOutput = gBufferNormal;
        GBufferMaterialOutput = gBufferMaterial;
        GBufferAuxOutput = gBufferAux;
        return;
    }
    if (uGBufferPass != 0)
    {
        vec4 center = renderScene(pixel + uTemporalJitter, vec2(0.0));
        float centerDepth = gPrimaryDepth;
        vec4 centerPosition = gBufferPosition;
        vec4 centerNormal = gBufferNormal;
        vec4 centerMaterial = gBufferMaterial;
        vec4 centerAux = gBufferAux;
        if (uAntiAliasing != 0)
        {
            const vec2 offset = vec2(0.25, 0.25);
            vec3 aaColor = vec3(0.0);
            aaColor += renderScene(pixel + uTemporalJitter + vec2(-offset.x, -offset.y), vec2(0.0)).rgb;
            aaColor += renderScene(pixel + uTemporalJitter + vec2( offset.x, -offset.y), vec2(0.0)).rgb;
            aaColor += renderScene(pixel + uTemporalJitter + vec2(-offset.x,  offset.y), vec2(0.0)).rgb;
            aaColor += renderScene(pixel + uTemporalJitter + vec2( offset.x,  offset.y), vec2(0.0)).rgb;
            center.rgb = aaColor * 0.25;
        }
        center.rgb = blendMissingDirectionGhosts(pixel + uTemporalJitter, center.rgb, centerDepth, centerMaterial);
        gPrimaryDepth = centerDepth;
        gBufferPosition = centerPosition;
        gBufferNormal = centerNormal;
        gBufferMaterial = centerMaterial;
        gBufferAux = centerAux;
        FragColor = vec4(center.rgb, centerDepth);
        GBufferPositionOutput = centerPosition;
        GBufferNormalOutput = centerNormal;
        GBufferMaterialOutput = centerMaterial;
        GBufferAuxOutput = centerAux;
        return;
    }

    GBufferPositionOutput = vec4(0.0);
    GBufferNormalOutput = vec4(0.0);
    GBufferMaterialOutput = vec4(-1.0, 0.0, 1.0, 0.0);
    GBufferAuxOutput = vec4(0.0, 1.0, 0.0, 0.0);
    vec4 accumulated;
    if (uAntiAliasing != 0)
    {
        // Four sub-pixel samples provide real supersampling for ray-marched detail.
        const vec2 offset = vec2(0.25, 0.25);
        vec4 sample00 = renderCameraSample(pixel + vec2(-offset.x, -offset.y), vec2(0.0));
        vec4 sample10 = renderCameraSample(pixel + vec2( offset.x, -offset.y), vec2(0.0));
        vec4 sample01 = renderCameraSample(pixel + vec2(-offset.x,  offset.y), vec2(0.0));
        vec4 sample11 = renderCameraSample(pixel + vec2( offset.x,  offset.y), vec2(0.0));
        accumulated = 0.25 * (sample00 + sample10 + sample01 + sample11);
    }
    else
    {
        accumulated = renderCameraSample(pixel, vec2(0.0));
    }

    // Ghost rays are blended after primary sampling so the direct scene retains
    // its depth for DOF and its G-buffer attributes for deferred lighting.
    accumulated.rgb = blendMissingDirectionGhosts(pixel, accumulated.rgb, accumulated.a, gBufferMaterial);
    // The scene pass writes linear primary-ray distance to alpha. The independent
    // camera program uses it for DOF and the display pass restores opaque alpha.
    vec4 postColor = applyCameraPostEffects(accumulated, pixel);
    FragColor = vec4(postColor.rgb, accumulated.a);
}

"""


# G-buffer deferred lighting pass: consumes primary surface attributes only.
GBUFFER_LIGHTING_FRAGMENT_SHADER = r"""#version 330 core
out vec4 FragColor;
uniform sampler2D uGAlbedoDepth;
uniform sampler2D uGPosition;
uniform sampler2D uGNormal;
uniform sampler2D uGMaterial;
uniform sampler2D uGAux;
uniform sampler2D uShadowTexture;
uniform vec4 uCameraPosition;
uniform vec4 uLightPosition;
uniform vec2 uResolution;
uniform float uSurfaceGlow;
uniform int uSceneAxisDisplay;
vec3 deferredAxisOverlay(vec4 p, vec3 baseColor)
{
    if (uSceneAxisDisplay == 0) return baseColor;
    vec3 axisColors[4] = vec3[4](vec3(1.0,0.24,0.22), vec3(0.28,1.0,0.34),
                                  vec3(0.28,0.58,1.0), vec3(1.0,0.78,0.22));
    vec3 overlay = vec3(0.0);
    float strength = 0.0;
    for (int axis=0; axis<4; ++axis)
    {
        float d = abs(p[axis]);
        float mask = (uSceneAxisDisplay == 1)
            ? 1.0-smoothstep(0.018,0.055,d)
            : 1.0-smoothstep(0.018,0.11,d);
        overlay += axisColors[axis]*mask;
        strength = max(strength,mask);
    }
    float alpha = (uSceneAxisDisplay == 1) ? min(0.78,0.72*strength)
                                           : min(0.55,0.42*strength);
    return mix(baseColor,overlay/max(strength,1e-4),alpha);
}
void main()
{
    vec2 uv = gl_FragCoord.xy / max(uResolution, vec2(1.0));
    vec4 albedoDepth = texture(uGAlbedoDepth, uv);
    vec4 material = texture(uGMaterial, uv);
    if (material.x < -2.5) // Light sphere: emissive, not directly lit again.
    {
        FragColor = albedoDepth;
        return;
    }
    if (material.x < -1.5) // Floor: light and shadow are resolved here.
    {
        vec4 floorPoint = texture(uGPosition, uv);
        vec4 floorNormal = normalize(texture(uGNormal, uv));
        vec4 floorAux = texture(uGAux, uv);
        vec4 floorToLight = uLightPosition - floorPoint;
        float floorDistance = length(floorToLight);
        vec4 floorLightDirection = floorToLight / max(floorDistance, 1e-5);
        float floorDiffuse = max(dot(floorNormal, floorLightDirection), 0.0);
        float floorVisibility = clamp(texture(uShadowTexture, uv).r, 0.0, 1.0);
        float floorAttenuation = 1.0 / (1.0 + 0.04 * floorDistance * floorDistance);
        float floorLighting = 0.18 + 0.82 * floorDiffuse * floorVisibility;
        vec3 floorColor = albedoDepth.rgb * floorLighting * floorAttenuation
                        + albedoDepth.rgb * uSurfaceGlow;
        floorColor = deferredAxisOverlay(floorPoint,floorColor);
        FragColor = vec4(floorColor, albedoDepth.a);
        return;
    }
    if (material.x < -0.5) // Background: no surface lighting.
    {
        FragColor = albedoDepth;
        return;
    }

    vec4 point = texture(uGPosition, uv);
    vec4 normal = normalize(texture(uGNormal, uv));
    vec4 aux = texture(uGAux, uv);
    vec4 toLight = uLightPosition - point;
    float lightDistance = length(toLight);
    vec4 lightDirection = toLight / max(lightDistance, 1e-5);
    float diffuse = max(dot(normal, lightDirection), 0.0);
    float visibility = clamp(texture(uShadowTexture, uv).r, 0.0, 1.0);
    float attenuation = 1.0 / (1.0 + 0.04 * lightDistance * lightDistance);
    float lighting = 0.18 + 0.82 * diffuse * visibility;
    vec3 color = albedoDepth.rgb * lighting * attenuation
               + albedoDepth.rgb * uSurfaceGlow;

    vec4 viewDirection = normalize(uCameraPosition - point);
    vec4 halfSum = lightDirection + viewDirection;
    float specular = 0.0;
    if (material.x > 0.5 && diffuse > 0.0 && dot(halfSum, halfSum) > 1e-8)
    {
        vec4 halfVector = normalize(halfSum);
        float nDotH = max(dot(normal, halfVector), 0.0);
        float gloss = mix(96.0, 5.0, clamp(material.y, 0.0, 1.0));
        specular = pow(nDotH, gloss);
    }
    color += vec3(1.0) * specular * clamp(aux.x, 0.0, 3.0) * 0.35;
    color = deferredAxisOverlay(point,color);
    FragColor = vec4(max(color, vec3(0.0)), albedoDepth.a);
}
"""

GBUFFER_OPTICAL_FRAGMENT_SHADER = r"""#version 330 core
out vec4 FragColor;
uniform sampler2D uGAlbedoDepth;
uniform sampler2D uGPosition;
uniform sampler2D uGNormal;
uniform sampler2D uGMaterial;
uniform sampler2D uGAux;
uniform sampler2D uLightingTexture;
uniform vec4 uCameraPosition;
uniform mat4 uRotation;
uniform vec2 uResolution;       // local tile / render-target dimensions
uniform vec2 uFullResolution;  // full image dimensions for camera projection
uniform vec2 uTileOrigin;      // tile offset in full-image pixels
uniform float uScreenshotFrameScale; // expands screen-space projection consistently with primary rays
uniform float uFov;
uniform float uCameraZoom;
uniform float uExposureEV;
uniform float uCameraContrast;
uniform float uCameraSaturation;
uniform float uLensVignette;
uniform int uToneMapping;
uniform int uProjectionMode;
uniform float uMaxDistance;
uniform int uMultiBounceEnabled;
uniform int uMaxOpticalBounces;

vec3 sampleStudioEnvironment(vec4 worldDirection, float roughness)
{
    vec4 localDirection = normalize(transpose(uRotation) * worldDirection);
    float h = localDirection.y;
    float skyAmount = smoothstep(-0.42, 0.72, h);
    vec3 env = mix(vec3(0.010, 0.014, 0.025), vec3(0.30, 0.37, 0.50), skyAmount);
    float r = clamp(roughness, 0.0, 1.0);
    float boxWidth = mix(7.0, 1.6, r);
    float softbox = exp(-pow((h - 0.48) * boxWidth, 2.0));
    float sideStrip = exp(-pow((localDirection.x + 0.42) * mix(13.0, 3.0, r), 2.0))
                    * exp(-pow((h - 0.02) * mix(4.0, 1.8, r), 2.0));
    env += vec3(0.76, 0.84, 0.98) * softbox * mix(0.92, 0.36, r);
    env += vec3(0.22, 0.27, 0.36) * sideStrip;
    return env;
}

bool projectToScreen(vec4 worldPoint, out vec2 uv)
{
    // The first implementation traces screen-space secondary rays in perspective
    // and orthographic projections. Other projection modes use the environment fallback.
    if (uProjectionMode != 0 && uProjectionMode != 1) return false;
    vec4 localPoint = transpose(uRotation) * (worldPoint - uCameraPosition);
    float fovScale = max(tan(radians(uFov) * 0.5) / max(uCameraZoom, 1e-3), 1e-4);
    vec2 globalUV;
    if (uProjectionMode == 0)
    {
        if (localPoint.z <= 0.01) return false;
        globalUV = vec2(
            0.5 + localPoint.x / (2.0 * localPoint.z * fovScale * (uFullResolution.x / max(uFullResolution.y, 1.0)) * uScreenshotFrameScale),
            0.5 + localPoint.y / (2.0 * localPoint.z * fovScale * uScreenshotFrameScale)
        );
    }
    else
    {
        globalUV = vec2(
            0.5 + localPoint.x / (2.0 * fovScale * (uFullResolution.x / max(uFullResolution.y, 1.0)) * uScreenshotFrameScale),
            0.5 + localPoint.y / (2.0 * fovScale * uScreenshotFrameScale)
        );
    }
    uv = (globalUV * uFullResolution - uTileOrigin) / max(uResolution, vec2(1.0));
    return all(greaterThan(uv, vec2(0.002))) && all(lessThan(uv, vec2(0.998)));
}

bool traceGBufferSecondary(vec4 origin, vec4 direction, out vec2 hitUV,
                           out vec4 hitPosition, out vec4 hitNormal,
                           out vec4 hitMaterial, out vec4 hitAux, out vec3 hitRadiance)
{
    vec4 rayDirection = normalize(direction);
    float startDepth = length(origin - uCameraPosition);
    float stepLength = max(0.012, startDepth * 0.009);
    for (int i = 4; i <= 64; ++i)
    {
        float travel = stepLength * float(i);
        if (travel > uMaxDistance * 1.5) break;
        vec4 expectedPoint = origin + rayDirection * travel;
        vec2 uv;
        if (!projectToScreen(expectedPoint, uv)) break;
        vec4 candidateMaterial = texture(uGMaterial, uv);
        // Category -1 is the background. Floor (-2), light (-3), and surfaces are hits.
        if (abs(candidateMaterial.x + 1.0) < 0.25) continue;
        vec4 candidatePosition = texture(uGPosition, uv);
        float tolerance = max(0.045, travel * 0.018);
        if (length(candidatePosition - expectedPoint) <= tolerance)
        {
            hitUV = uv;
            hitPosition = candidatePosition;
            hitNormal = normalize(texture(uGNormal, uv));
            hitMaterial = candidateMaterial;
            hitAux = texture(uGAux, uv);
            hitRadiance = texture(uLightingTexture, uv).rgb;
            return true;
        }
    }
    return false;
}

vec3 secondaryRadiance(vec4 origin, vec4 direction, float roughness)
{
    vec2 hitUV;
    vec4 hitPosition;
    vec4 hitNormal;
    vec4 hitMaterial;
    vec4 hitAux;
    vec3 hitRadiance;
    if (traceGBufferSecondary(origin, direction, hitUV, hitPosition, hitNormal,
                              hitMaterial, hitAux, hitRadiance))
        return hitRadiance;
    return sampleStudioEnvironment(direction, roughness);
}

// Iterative screen-space reflection path. Each hit can itself be reflective,
// so mirror-to-mirror and mirror-to-metallic paths continue until energy is
// exhausted or the configured bounded depth is reached. This replaces the old
// one-hit-only SSR behavior in the deferred renderer.
vec3 secondaryReflectionStack(vec4 origin, vec4 direction, float roughness)
{
    vec3 radiance = vec3(0.0);
    float throughput = 1.0;
    vec4 rayOrigin = origin;
    vec4 rayDirection = normalize(direction);
    float rayRoughness = clamp(roughness, 0.0, 1.0);
    int bounceLimit = (uMultiBounceEnabled != 0)
        ? clamp(uMaxOpticalBounces, 1, 16) : 1;
    for (int bounce = 0; bounce < 16; ++bounce)
    {
        if (bounce >= bounceLimit) break;
        vec2 hitUV;
        vec4 hitPosition;
        vec4 hitNormal;
        vec4 hitMaterial;
        vec4 hitAux;
        vec3 hitRadiance;
        if (!traceGBufferSecondary(rayOrigin, rayDirection, hitUV, hitPosition,
                                   hitNormal, hitMaterial, hitAux, hitRadiance))
        {
            radiance += throughput * sampleStudioEnvironment(rayDirection, rayRoughness);
            return radiance;
        }

        // Light spheres and ordinary surfaces terminate the reflected path.
        if (hitMaterial.x < -2.5 || hitMaterial.x < -0.5 && hitMaterial.x > -1.5)
        {
            radiance += throughput * hitRadiance;
            return radiance;
        }

        vec4 normal = normalize(hitNormal);
        if (dot(normal, rayDirection) > 0.0) normal = -normal;
        float reflectance = 0.0;
        float nextRoughness = clamp(hitMaterial.y, 0.0, 1.0);
        if (hitMaterial.x < -1.5 && hitMaterial.x > -2.5)
        {
            // Floor: material mode is stored in z, reflection strength in aux.x.
            int floorMode = int(floor(hitMaterial.z + 0.5));
            float floorStrength = clamp(hitAux.x / 3.0, 0.0, 1.0);
            if (floorMode == 2) reflectance = floorStrength;
            else if (floorMode == 1) reflectance = floorStrength * 0.82;
        }
        else if (hitMaterial.x >= -0.5)
        {
            int mode = int(floor(hitMaterial.x + 0.5));
            float ior = max(hitMaterial.z, 1.001);
            float strength = clamp(hitAux.x, 0.0, 3.0);
            float cosine = clamp(-dot(rayDirection, normal), 0.0, 1.0);
            float f0 = pow((ior - 1.0) / (ior + 1.0), 2.0);
            float fresnel = f0 + (1.0 - f0) * pow(1.0 - cosine, 5.0);
            if (mode == 4) reflectance = clamp(strength / 3.0, 0.0, 1.0);
            else if (mode == 1) reflectance = clamp((0.28 + 0.55 * fresnel) * strength, 0.0, 0.96);
            else if (mode == 2) reflectance = clamp(fresnel * strength, 0.0, 0.92);
            else if (mode == 3) reflectance = clamp(fresnel * max(strength / 3.0, 0.15), 0.0, 0.92);
        }

        // The non-reflected part is the directly lit hit surface. Mirrors at
        // full strength contribute no diffuse term, as expected physically.
        radiance += throughput * hitRadiance * (1.0 - reflectance);
        throughput *= reflectance;
        if (throughput < 0.006) return radiance;

        rayDirection = normalize(reflect(rayDirection, normal));
        rayRoughness = nextRoughness;
        rayOrigin = hitPosition + normal * 0.012 + rayDirection * 0.006;
    }
    return radiance + throughput * sampleStudioEnvironment(rayDirection, rayRoughness);
}

void main()
{
    vec2 uv = gl_FragCoord.xy / max(uResolution, vec2(1.0));
    vec4 albedoDepth = texture(uGAlbedoDepth, uv);
    vec4 material = texture(uGMaterial, uv);
    vec4 aux = texture(uGAux, uv);
    vec3 color = texture(uLightingTexture, uv).rgb;

    // Categories -1 background, -2 floor, -3 light sphere; non-negative values are material modes.
    if (material.x > -0.5)
    {
        vec4 point = texture(uGPosition, uv);
        vec4 normal = normalize(texture(uGNormal, uv));
        vec4 incident = normalize(point - uCameraPosition);
        if (dot(normal, incident) > 0.0) normal = -normal;
        int mode = int(floor(material.x + 0.5));
        float roughness = clamp(material.y, 0.0, 1.0);
        float ior = max(material.z, 1.001);
        float transmission = clamp(material.w, 0.0, 1.0);
        float reflectionStrength = clamp(aux.x, 0.0, 3.0);
        float nDotV = clamp(dot(normal, -incident), 0.0, 1.0);
        float f0 = pow((ior - 1.0) / (ior + 1.0), 2.0);
        float fresnel = f0 + (1.0 - f0) * pow(1.0 - nDotV, 5.0);
        if (mode == 3 || (mode > 0 && reflectionStrength > 1e-5))
        {
        vec4 reflectedDirection = normalize(reflect(incident, normal));
        vec3 reflected = secondaryRadiance(point + normal * 0.012, reflectedDirection, roughness);
        if (mode == 1) // Metallic
        {
            float amount = clamp((0.28 + 0.55 * fresnel) * reflectionStrength, 0.0, 0.96);
            color = mix(color, reflected * mix(vec3(0.92, 0.95, 1.0), albedoDepth.rgb, 0.78), amount);
        }
        else if (mode == 2) // Dielectric clearcoat
        {
            color = mix(color, reflected, clamp(fresnel * reflectionStrength, 0.0, 0.90));
        }
        else if (mode == 3) // Glass: a separate screen-space transmission path, with environment fallback
        {
            vec4 transmittedDirection = refract(incident, normal, 1.0 / ior);
            if (dot(transmittedDirection, transmittedDirection) < 1e-8)
                transmittedDirection = reflectedDirection;
            vec3 transmitted = secondaryRadiance(point - normal * 0.012, transmittedDirection, roughness);
            transmitted *= mix(vec3(1.0), albedoDepth.rgb, 0.18 + 0.22 * (1.0 - transmission));
            float reflectionWeight = clamp((reflectionStrength / 3.0) * mix(fresnel, 0.92, reflectionStrength / 3.0), 0.0, 0.92);
            color = mix(transmitted, reflected, reflectionWeight);
        }
        else if (mode == 4) // Mirror / chrome
        {
            float amount = clamp(reflectionStrength / 3.0, 0.0, 1.0);
            color = mix(color, reflected * albedoDepth.rgb, amount);
        }
        }
    }
    else if (material.x < -1.5 && material.x > -2.5)
    {
        // Floor uses its own mode in material.z and reflection amount in aux.x.
        int floorMode = int(floor(material.z + 0.5));
        float roughness = clamp(material.y, 0.0, 1.0);
        if (floorMode != 0 && aux.x > 1e-4)
        {
            vec4 point = texture(uGPosition, uv);
            vec4 normal = vec4(0.0, 1.0, 0.0, 0.0);
            vec4 incident = normalize(point - uCameraPosition);
            vec4 reflectedDirection = normalize(reflect(incident, normal));
            vec3 reflected = secondaryRadiance(point + normal * 0.012, reflectedDirection, roughness);
            float amount = clamp(aux.x / 3.0, 0.0, 1.0);
            if (floorMode == 2) color = mix(color, reflected * albedoDepth.rgb, amount);
            else color = mix(color, reflected * mix(vec3(0.70), albedoDepth.rgb, 0.72), amount * 0.86);
        }
    }

    // Camera color pipeline is applied after optics; alpha retains linear primary depth for DOF.
    color *= exp2(uExposureEV);
    float luminance = dot(color, vec3(0.2126, 0.7152, 0.0722));
    color = mix(vec3(luminance), color, uCameraSaturation);
    color = max((color - vec3(0.18)) * uCameraContrast + vec3(0.18), vec3(0.0));
    if (uToneMapping == 1) color = color / (vec3(1.0) + color);
    else if (uToneMapping == 2)
        color = clamp((color * (2.51 * color + 0.03)) / (color * (2.43 * color + 0.59) + 0.14), 0.0, 1.0);
    if (uLensVignette > 1e-6)
    {
        vec2 screen = (uv * 2.0 - 1.0) * vec2(uResolution.x / max(uResolution.y, 1.0), 1.0);
        float cornerRadius = length(screen) / max(length(vec2(uResolution.x / max(uResolution.y, 1.0), 1.0)), 1e-5);
        color *= 1.0 - uLensVignette * smoothstep(0.25, 1.0, cornerRadius);
    }
    FragColor = vec4(max(color, vec3(0.0)), albedoDepth.a);
}
"""

CAMERA_POST_FRAGMENT_SHADER = r"""#version 460 core
out vec4 FragColor;
uniform sampler2D uSceneTexture;
uniform vec2 uResolution;
uniform float uDofPixelScale;
uniform int uDepthOfFieldEnabled;
uniform float uFocusDistance;
uniform int uAutofocusEnabled;
uniform vec2 uFocusPoint;
uniform float uMaxFocusDistance;
uniform float uApertureRadius;
uniform int uDofSamples;
uniform float uChromaticAberration;

vec3 applyChromaticAberration(vec2 uv, vec3 baseColor)
{
    if (uChromaticAberration <= 1e-6) return baseColor;
    vec2 radialPixels = (uv - 0.5) * uResolution;
    float radialLength = length(radialPixels);
    vec2 shiftPixels = radialLength > 1e-6
        ? radialPixels / radialLength * uChromaticAberration * min(uResolution.x, uResolution.y)
        : vec2(0.0);
    vec2 shiftUV = shiftPixels / max(uResolution, vec2(1.0));
    vec2 redUV = clamp(uv + shiftUV, vec2(0.0), vec2(1.0));
    vec2 blueUV = clamp(uv - shiftUV, vec2(0.0), vec2(1.0));
    float red = texture(uSceneTexture, redUV).r;
    float blue = texture(uSceneTexture, blueUV).b;
    return vec3(red, baseColor.g, blue);
}

vec2 dofDiskPoint(int index, int count)
{
    float fi = float(index);
    float radius = sqrt((fi + 0.5) / max(float(count), 1.0));
    float angle = fi * 2.399963229728653;
    return radius * vec2(cos(angle), sin(angle));
}

void main()
{
    vec2 uv = gl_FragCoord.xy / max(uResolution, vec2(1.0));
    vec4 center = texture(uSceneTexture, uv);
    vec3 outputColor = center.rgb;

    if (uDepthOfFieldEnabled != 0 && uApertureRadius > 1e-6 && center.a > 0.0)
    {
        float centerDepth = center.a;
        float focus = max(uFocusDistance, 1e-3);
        if (uAutofocusEnabled != 0)
        {
            vec2 focusUV = clamp(uFocusPoint, vec2(0.0), vec2(1.0));
            float sampledFocusDepth = texture(uSceneTexture, focusUV).a;
            // Background depth is MAX_DISTANCE; retain manual focus if the
            // selected ray does not hit a surface.
            if (sampledFocusDepth > 0.0 && sampledFocusDepth < uMaxFocusDistance * 0.999)
                focus = sampledFocusDepth;
        }
        float coc = abs(centerDepth - focus) / max(centerDepth, 0.05);
        float radiusPixels = clamp(coc * uApertureRadius * uDofPixelScale * 0.25, 0.0, 20.0);
        if (radiusPixels >= 0.35)
        {
            int sampleCount = clamp(uDofSamples, 4, 8);
            vec3 colorSum = center.rgb * 1.35;
            float weightSum = 1.35;
            for (int i = 0; i < 8; ++i)
            {
                if (i >= sampleCount) break;
                vec2 offsetPixels = dofDiskPoint(i, sampleCount) * radiusPixels;
                vec2 sampleUV = uv + offsetPixels / max(uResolution, vec2(1.0));
                vec4 sampleColorDepth = texture(uSceneTexture, sampleUV);
                float depthDelta = abs(sampleColorDepth.a - centerDepth);
                float depthWeight = exp(-depthDelta / max(0.025 * centerDepth, 0.02));
                float radialWeight = 1.0 - 0.25 * length(offsetPixels) / max(radiusPixels, 1.0);
                float weight = max(depthWeight * radialWeight, 0.015);
                colorSum += sampleColorDepth.rgb * weight;
                weightSum += weight;
            }
            outputColor = colorSum / max(weightSum, 1e-5);
        }
    }

    outputColor = applyChromaticAberration(uv, outputColor);
    FragColor = vec4(outputColor, center.a);
}
"""


def _load_shader_module_bundle():
    module_dir = Path(__file__).resolve().parent / "MandelJuliaV3.6.0_shaders"
    module_files = sorted(module_dir.glob("scene_*.glsl"))
    if not module_files:
        return FRAGMENT_SHADER
    try:
        assembled = "".join(path.read_text(encoding="utf-8") for path in module_files)
        if not assembled.lstrip().startswith("#version"):
            raise ValueError("scene shader modules must begin with #version")
        # Only V3.5.1 module sources may be loaded; older V2.9.4 modules are ignored.
        # Never silently load it if it predates the required G-buffer interface.
        required_tokens = (
            "uniform int uGBufferPass;",
            "uniform int uMovementProbeEnabled;",
            "uniform float uCameraZoom;",
            "uniform vec2 uTemporalJitter;",
            "layout(location = 4) out vec4 GBufferAuxOutput;",
            "gBufferMaterial",
            "void analyzeFractalOrbitData(",
            "void cacheFractalNormalFromJacobian(",
            "gFractalOrbitCacheHasSmooth",
        )
        if not all(token in assembled for token in required_tokens):
            raise ValueError("external scene modules are older than the V3.3 orbit/Jacobian interface")
        return assembled
    except Exception as error:
        print(f"Shader module load failed; using embedded shader source: {error}")
        return FRAGMENT_SHADER


def _load_camera_post_shader():
    module_path = Path(__file__).resolve().parent / "MandelJuliaV3.6.0_shaders" / "camera_dof.frag"
    try:
        if not module_path.exists():
            return CAMERA_POST_FRAGMENT_SHADER
        module_source = module_path.read_text(encoding="utf-8")
        if ("uniform float uChromaticAberration;" not in module_source
                or "uniform int uAutofocusEnabled;" not in module_source):
            raise ValueError("external camera shader predates the V3.6 autofocus interface")
        return module_source
    except Exception as error:
        print(f"Camera shader module load failed; using embedded source: {error}")
        return CAMERA_POST_FRAGMENT_SHADER


FRAGMENT_SHADER = _load_shader_module_bundle()
CAMERA_POST_FRAGMENT_SHADER = _load_camera_post_shader()


# =============================================================================
# 6. 4D camera mathematics
# =============================================================================

def rotation4(i, j, angle):
    """Return a rotation matrix in the plane of coordinates i and j."""
    rotation = np.eye(4, dtype=np.float32)

    c = math.cos(angle)
    s = math.sin(angle)

    rotation[i, i] = c
    rotation[j, j] = c
    rotation[i, j] = -s
    rotation[j, i] = s

    return rotation


def apply_rotation(camera_rotation, i, j, angle):
    """Compose a rotation with the current camera orientation."""
    return camera_rotation @ rotation4(i, j, angle)


def camera_forward(rotation):
    """Return the camera's local forward direction in 4D."""
    local_forward = np.array(
        [0.0, 0.0, 1.0, 0.0],
        dtype=np.float32,
    )
    return rotation @ local_forward


def rotation_looking_toward(direction):
    """Build a proper 4D rotation whose local +Z axis points along direction."""
    forward = np.asarray(direction, dtype=np.float64)
    length = float(np.linalg.norm(forward))
    if not math.isfinite(length) or length < 1e-10:
        return np.eye(4, dtype=np.float32)
    forward /= length
    # Construct the remaining basis vectors by Gram-Schmidt, keeping local +Z
    # (column 2) equal to the desired viewing direction.
    columns = [None, None, forward, None]
    candidates = np.eye(4, dtype=np.float64)
    order = (0, 1, 3, 2)
    for axis in order:
        if axis == 2:
            continue
        candidate = candidates[:, axis].copy()
        for existing in columns:
            if existing is not None:
                candidate -= np.dot(candidate, existing) * existing
        norm = float(np.linalg.norm(candidate))
        if norm > 1e-8:
            columns[axis] = candidate / norm
    # Numerical fallback: complete any missing column with a stable orthogonal
    # direction. In 4D at most one standard basis candidate should be degenerate.
    for axis in range(4):
        if columns[axis] is not None:
            continue
        for candidate in candidates.T:
            candidate = candidate.copy()
            for existing in columns:
                if existing is not None:
                    candidate -= np.dot(candidate, existing) * existing
            norm = float(np.linalg.norm(candidate))
            if norm > 1e-8:
                columns[axis] = candidate / norm
                break
    matrix = np.column_stack(columns)
    if np.linalg.det(matrix) < 0.0:
        matrix[:, 3] *= -1.0
    return matrix.astype(np.float32)


def create_camera_position():
    return np.array(
        [0.0, 0.0, -3.0, 0.0],
        dtype=np.float32,
    )


def create_light_position():
    return np.array(
        [0.0, 0.0, -1.5, 0.0],
        dtype=np.float32,
    )


# =============================================================================
# 7. OpenGL setup and uniform helpers
# =============================================================================


def _stub_glsl_function_bodies(shader: str, function_names):
    """Create an explicit benchmark-only component stub; normal variant builds never call this."""
    names = set(function_names)
    signature = re.compile(
        r"(?m)^(?P<indent>\s*)(?P<rtype>void|bool|int|float|vec[234]|mat[234])\s+"
        r"(?P<name>[A-Za-z_]\w*)\s*\("
    )
    replacements = []
    for match in signature.finditer(shader):
        if match.group("name") not in names:
            continue
        close_paren = shader.find(")", match.end())
        if close_paren < 0:
            continue
        open_brace = shader.find("{", close_paren)
        semicolon = shader.find(";", close_paren)
        if open_brace < 0 or (semicolon >= 0 and semicolon < open_brace):
            continue
        depth = 0
        end = None
        for pos in range(open_brace, len(shader)):
            if shader[pos] == "{":
                depth += 1
            elif shader[pos] == "}":
                depth -= 1
                if depth == 0:
                    end = pos + 1
                    break
        if end is None:
            raise RuntimeError(f"Unbalanced GLSL function body: {match.group('name')}")
        rtype = match.group("rtype")
        if rtype == "void":
            body = "{}"
        elif rtype == "bool":
            body = "{ return false; }"
        elif rtype == "int":
            body = "{ return 0; }"
        elif rtype == "float":
            body = "{ return 0.0; }"
        elif rtype.startswith("vec"):
            body = f"{{ return {rtype}(0.0); }}"
        elif rtype.startswith("mat"):
            body = f"{{ return {rtype}(1.0); }}"
        else:
            continue
        replacements.append((open_brace, end, body))
    for start, end, body in reversed(replacements):
        shader = shader[:start] + body + shader[end:]
    return shader


# -----------------------------------------------------------------------------
# GLSL dependency compiler
# -----------------------------------------------------------------------------

_GLSL_TOKEN_RE = re.compile(
    r"//[^\n]*|/\*[\s\S]*?\*/|\"(?:\\.|[^\"\\])*\"|"
    r"[A-Za-z_]\w*|(?:\d+\.\d*|\.\d+|\d+)(?:[eE][+-]?\d+)?|"
    r"==|!=|<=|>=|&&|\|\||\+\+|--|\+=|-=|\*=|/=|[^\s]",
    re.MULTILINE,
)

_GLSL_UNKNOWN = object()
_GLSL_DEPENDENCY_LAST_REPORT = {}


def _glsl_tokens(source: str):
    """Return code tokens with source spans; comments and string contents are ignored."""
    result = []
    for match in _GLSL_TOKEN_RE.finditer(source):
        token = match.group(0)
        if token.startswith("//") or token.startswith("/*") or token.startswith('"'):
            continue
        result.append((token, match.start(), match.end()))
    return result


def _glsl_matching_token(tokens, start_index: int, opening: str, closing: str) -> int:
    depth = 0
    for index in range(start_index, len(tokens)):
        token = tokens[index][0]
        if token == opening:
            depth += 1
        elif token == closing:
            depth -= 1
            if depth == 0:
                return index
    raise ValueError(f"Unbalanced GLSL delimiter {opening}{closing} at token {start_index}")


def _parse_glsl_function_definitions(source: str):
    """Locate top-level GLSL function definitions, including overloads."""
    tokens = _glsl_tokens(source)
    definitions = []
    index = 0
    brace_depth = 0
    while index < len(tokens):
        token = tokens[index][0]
        if token == "{" and brace_depth == 0:
            # Function definitions have a closing ')' immediately before '{'.
            if index > 0 and tokens[index - 1][0] == ")":
                depth = 1
                open_paren = index - 2
                while open_paren >= 0 and depth:
                    value = tokens[open_paren][0]
                    if value == ")":
                        depth += 1
                    elif value == "(":
                        depth -= 1
                    open_paren -= 1
                name_index = open_paren
                if depth == 0 and name_index > 0:
                    name = tokens[name_index][0]
                    return_type = tokens[name_index - 1][0]
                    if re.fullmatch(r"[A-Za-z_]\w*", name) and re.fullmatch(r"[A-Za-z_]\w*", return_type):
                        close_brace = _glsl_matching_token(tokens, index, "{", "}")
                        definitions.append({
                            "name": name,
                            "start": tokens[name_index - 1][1],
                            "end": tokens[close_brace][2],
                            "body_start": tokens[index][2],
                            "body_end": tokens[close_brace][1],
                        })
                        index = close_brace + 1
                        continue
            brace_depth = 1
        elif token == "{":
            brace_depth += 1
        elif token == "}":
            brace_depth -= 1
        index += 1
    return definitions



def _parse_glsl_function_prototypes(source: str):
    """Locate top-level forward declarations so unused prototypes can be removed too."""
    tokens = _glsl_tokens(source)
    prototypes = []
    brace_depth = 0
    index = 0
    while index < len(tokens):
        token = tokens[index][0]
        if token == "(" and brace_depth == 0 and index >= 2:
            name = tokens[index - 1][0]
            return_type = tokens[index - 2][0]
            try:
                close_paren = _glsl_matching_token(tokens, index, "(", ")")
            except ValueError:
                index += 1
                continue
            if (close_paren + 1 < len(tokens)
                    and tokens[close_paren + 1][0] == ";"
                    and re.fullmatch(r"[A-Za-z_]\w*", name)
                    and re.fullmatch(r"[A-Za-z_]\w*", return_type)):
                prototypes.append({
                    "name": name,
                    "start": tokens[index - 2][1],
                    "end": tokens[close_paren + 1][2],
                })
                index = close_paren + 2
                continue
        elif token == "{":
            brace_depth += 1
        elif token == "}":
            brace_depth -= 1
        index += 1
    return prototypes

def _glsl_skip_space_comments(source: str, index: int) -> int:
    while index < len(source):
        if source[index].isspace():
            index += 1
        elif source.startswith("//", index):
            newline = source.find("\n", index)
            index = len(source) if newline < 0 else newline + 1
        elif source.startswith("/*", index):
            close = source.find("*/", index + 2)
            if close < 0:
                raise ValueError("Unterminated GLSL block comment")
            index = close + 2
        else:
            break
    return index


def _glsl_statement_end(source: str, start: int) -> int:
    """Find the end of one GLSL statement, preserving nested control statements."""
    start = _glsl_skip_space_comments(source, start)
    if start >= len(source):
        return start
    first_match = re.match(r"([A-Za-z_]\w*)", source[start:])
    first = first_match.group(1) if first_match else ""

    if source[start] == "{":
        depth = 0
        index = start
        while index < len(source):
            if source.startswith("//", index):
                newline = source.find("\n", index)
                index = len(source) if newline < 0 else newline + 1
                continue
            if source.startswith("/*", index):
                close = source.find("*/", index + 2)
                if close < 0:
                    raise ValueError("Unterminated GLSL block comment")
                index = close + 2
                continue
            if source[index] == "{":
                depth += 1
            elif source[index] == "}":
                depth -= 1
                if depth == 0:
                    return index + 1
            index += 1
        raise ValueError("Unclosed GLSL compound statement")

    if first in ("if", "for", "while", "switch"):
        tokens = _glsl_tokens(source[start:])
        open_paren = next((i for i, item in enumerate(tokens) if item[0] == "("), None)
        if open_paren is None:
            raise ValueError(f"GLSL {first} statement has no condition")
        close_paren = _glsl_matching_token(tokens, open_paren, "(", ")")
        branch_start = start + tokens[close_paren][2]
        branch_end = _glsl_statement_end(source, branch_start)
        if first == "if":
            after_then = _glsl_skip_space_comments(source, branch_end)
            if re.match(r"else\b", source[after_then:]):
                else_start = _glsl_skip_space_comments(source, after_then + 4)
                return _glsl_statement_end(source, else_start)
        return branch_end

    if first == "do":
        body_end = _glsl_statement_end(source, start + 2)
        while_start = _glsl_skip_space_comments(source, body_end)
        if not re.match(r"while\b", source[while_start:]):
            raise ValueError("GLSL do statement has no trailing while")
        tokens = _glsl_tokens(source[while_start:])
        open_paren = next(i for i, item in enumerate(tokens) if item[0] == "(")
        close_paren = _glsl_matching_token(tokens, open_paren, "(", ")")
        after_condition = _glsl_skip_space_comments(source, while_start + tokens[close_paren][2])
        return after_condition + 1 if after_condition < len(source) and source[after_condition] == ";" else after_condition

    paren_depth = bracket_depth = brace_depth = 0
    index = start
    while index < len(source):
        if source.startswith("//", index):
            newline = source.find("\n", index)
            index = len(source) if newline < 0 else newline + 1
            continue
        if source.startswith("/*", index):
            close = source.find("*/", index + 2)
            if close < 0:
                raise ValueError("Unterminated GLSL block comment")
            index = close + 2
            continue
        char = source[index]
        if char == "(": paren_depth += 1
        elif char == ")": paren_depth -= 1
        elif char == "[": bracket_depth += 1
        elif char == "]": bracket_depth -= 1
        elif char == "{": brace_depth += 1
        elif char == "}": brace_depth -= 1
        elif char == ";" and paren_depth == 0 and bracket_depth == 0 and brace_depth == 0:
            return index + 1
        index += 1
    raise ValueError(f"GLSL statement is missing a semicolon: {source[start:start + 80]!r}")


def _glsl_statement_info(source: str, start: int):
    start = _glsl_skip_space_comments(source, start)
    tokens = _glsl_tokens(source[start:])
    if not tokens:
        return {"kind": "empty", "end": start}
    first = tokens[0][0]

    if first in ("if", "for", "while", "switch"):
        open_paren = next((i for i, item in enumerate(tokens) if item[0] == "("), None)
        if open_paren is None:
            raise ValueError(f"GLSL {first} statement has no condition")
        close_paren = _glsl_matching_token(tokens, open_paren, "(", ")")
        condition_start = start + tokens[open_paren][2]
        condition_end = start + tokens[close_paren][1]
        then_start = _glsl_skip_space_comments(source, start + tokens[close_paren][2])
        then_end = _glsl_statement_end(source, then_start)
        info = {
            "kind": first, "start": start,
            "condition": source[condition_start:condition_end],
            "then_start": then_start, "then_end": then_end,
            "else_start": None, "else_end": None, "end": then_end,
        }
        if first == "if":
            after_then = _glsl_skip_space_comments(source, then_end)
            if re.match(r"else\b", source[after_then:]):
                else_start = _glsl_skip_space_comments(source, after_then + 4)
                else_end = _glsl_statement_end(source, else_start)
                info.update(else_start=else_start, else_end=else_end, end=else_end)
        return info

    if first == "do":
        end = _glsl_statement_end(source, start)
        return {"kind": "loop", "start": start, "end": end}

    if source[start] == "{":
        end = _glsl_statement_end(source, start)
        return {"kind": "block", "start": start, "end": end,
                "inner_start": start + 1, "inner_end": end - 1}

    end = _glsl_statement_end(source, start)
    return {"kind": "simple", "start": start, "end": end, "first": first}


def _glsl_statement_always_returns(source: str, info) -> bool:
    kind = info["kind"]
    if kind == "simple":
        return info.get("first") in ("return", "discard")
    if kind == "block":
        return _glsl_sequence_always_returns(source, info["inner_start"], info["inner_end"])
    if kind == "if":
        then_info = _glsl_statement_info(source, info["then_start"])
        if not _glsl_statement_always_returns(source, then_info) or info["else_start"] is None:
            return False
        else_info = _glsl_statement_info(source, info["else_start"])
        return _glsl_statement_always_returns(source, else_info)
    return False


def _glsl_sequence_always_returns(source: str, start: int, end: int) -> bool:
    position = start
    while True:
        position = _glsl_skip_space_comments(source, position)
        if position >= end:
            return False
        info = _glsl_statement_info(source, position)
        if info["end"] <= position or info["end"] > end:
            return False
        if _glsl_statement_always_returns(source, info):
            return True
        position = info["end"]


def _remove_glsl_unreachable_after_returns(source: str):
    """Drop statements after a statement proven to return on every control path."""
    replacements = []
    for function in _parse_glsl_function_definitions(source):
        body = source[function["body_start"]:function["body_end"]]
        position = 0
        while True:
            position = _glsl_skip_space_comments(body, position)
            if position >= len(body):
                break
            info = _glsl_statement_info(body, position)
            if info["end"] <= position:
                break
            if _glsl_statement_always_returns(body, info):
                cut_start = function["body_start"] + info["end"]
                if cut_start < function["body_end"]:
                    replacements.append((cut_start, function["body_end"], "\n"))
                break
            position = info["end"]
    for start, end, replacement in sorted(replacements, reverse=True):
        source = source[:start] + replacement + source[end:]
    return source, len(replacements)


def _split_glsl_boolean_operator(expression: str, operator: str):
    depth = 0
    index = 0
    while index <= len(expression) - len(operator):
        char = expression[index]
        if char == "(": depth += 1
        elif char == ")": depth -= 1
        if depth == 0 and expression.startswith(operator, index):
            return expression[:index], expression[index + len(operator):]
        index += 1
    return None


def _evaluate_object_mode_condition(expression: str, object_mode: int, known_constants=None):
    """Three-valued evaluator for object mode and explicitly fixed pass constants."""
    expression = re.sub(r"//[^\n]*|/\*[\s\S]*?\*/", " ", expression).strip()
    while expression.startswith("(") and expression.endswith(")"):
        depth = 0
        wraps_all = True
        for index, char in enumerate(expression):
            if char == "(": depth += 1
            elif char == ")":
                depth -= 1
                if depth == 0 and index != len(expression) - 1:
                    wraps_all = False
                    break
        if not wraps_all:
            break
        expression = expression[1:-1].strip()

    split = _split_glsl_boolean_operator(expression, "||")
    if split:
        left = _evaluate_object_mode_condition(split[0], object_mode, known_constants)
        right = _evaluate_object_mode_condition(split[1], object_mode, known_constants)
        if left is True or right is True: return True
        if left is False and right is False: return False
        return _GLSL_UNKNOWN
    split = _split_glsl_boolean_operator(expression, "&&")
    if split:
        left = _evaluate_object_mode_condition(split[0], object_mode, known_constants)
        right = _evaluate_object_mode_condition(split[1], object_mode, known_constants)
        if left is False or right is False: return False
        if left is True and right is True: return True
        return _GLSL_UNKNOWN
    if expression.startswith("!") and not expression.startswith("!="):
        value = _evaluate_object_mode_condition(expression[1:], object_mode, known_constants)
        return _GLSL_UNKNOWN if value is _GLSL_UNKNOWN else not value

    expression = re.sub(r"\buObjectMode\b", str(int(object_mode)), expression)
    for uniform_name, constant_value in (known_constants or {}).items():
        expression = re.sub(rf"\b{re.escape(uniform_name)}\b", str(int(constant_value)), expression)
    match = re.fullmatch(r"\s*(-?\d+)\s*(==|!=|<=|>=|<|>)\s*(-?\d+)\s*", expression)
    if match:
        left, operator, right = int(match.group(1)), match.group(2), int(match.group(3))
        return {
            "==": left == right, "!=": left != right,
            "<": left < right, ">": left > right,
            "<=": left <= right, ">=": left >= right,
        }[operator]
    if expression == "true": return True
    if expression == "false": return False
    return _GLSL_UNKNOWN


def _prune_object_mode_if_statements(source: str, object_mode: int, known_constants=None):
    """Resolve if/else branches made constant by fixed object and pass modes."""
    pruned = 0
    for _ in range(512):
        tokens = _glsl_tokens(source)
        candidates = []
        for index, item in enumerate(tokens[:-1]):
            if item[0] != "if" or tokens[index + 1][0] != "(":
                continue
            open_paren = index + 1
            close_paren = _glsl_matching_token(tokens, open_paren, "(", ")")
            condition = source[tokens[open_paren][2]:tokens[close_paren][1]]
            value = _evaluate_object_mode_condition(condition, object_mode, known_constants)
            if value is _GLSL_UNKNOWN:
                continue
            then_start = _glsl_skip_space_comments(source, tokens[close_paren][2])
            then_end = _glsl_statement_end(source, then_start)
            after_then = _glsl_skip_space_comments(source, then_end)
            replacement = ""
            end = then_end
            if re.match(r"else\b", source[after_then:]):
                else_start = _glsl_skip_space_comments(source, after_then + 4)
                end = _glsl_statement_end(source, else_start)
                if value:
                    replacement = source[then_start:then_end]
                else:
                    replacement = source[else_start:end]
            elif value:
                replacement = source[then_start:then_end]
            candidates.append((item[1], end, replacement))
        if not candidates:
            break
        # Apply all non-overlapping constant branches in one tokenization pass.
        # Nested candidates overlap; leave their enclosing branch for the next
        # iteration so source offsets remain correct. This avoids one full-source
        # retokenization for every independent if statement.
        selected = []
        occupied = []
        for candidate in sorted(candidates, key=lambda value: value[0], reverse=True):
            start, end, replacement = candidate
            if any(not (end <= other_start or start >= other_end)
                   for other_start, other_end in occupied):
                continue
            selected.append(candidate)
            occupied.append((start, end))
        if not selected:
            break
        for start, end, replacement in sorted(selected, key=lambda value: value[0], reverse=True):
            source = source[:start] + replacement + source[end:]
        pruned += len(selected)
    return source, pruned


def _compile_glsl_function_dependencies(source: str, variant: str):
    """Emit only function definitions reachable from fragment main()."""
    source, removed_tail_statements = _remove_glsl_unreachable_after_returns(source)

    functions = _parse_glsl_function_definitions(source)
    definitions_by_name = {}
    for function in functions:
        definitions_by_name.setdefault(function["name"], []).append(function)
    if not definitions_by_name.get("main"):
        raise RuntimeError("GLSL dependency compiler could not find fragment main().")

    graph = {}
    for function in functions:
        body_tokens = _glsl_tokens(source[function["body_start"]:function["body_end"]])
        calls = set()
        for index, item in enumerate(body_tokens[:-1]):
            name = item[0]
            if name in definitions_by_name and body_tokens[index + 1][0] == "(":
                calls.add(name)
        graph.setdefault(function["name"], set()).update(calls)

    reachable = set()
    pending = ["main"]
    while pending:
        name = pending.pop()
        if name in reachable:
            continue
        reachable.add(name)
        pending.extend(graph.get(name, ()) - reachable)

    unresolved_custom_calls = sorted({
        call
        for name in reachable
        for call in graph.get(name, ())
        if call not in definitions_by_name
    })
    if unresolved_custom_calls:
        raise RuntimeError(f"GLSL dependency graph contains unresolved calls: {unresolved_custom_calls}")

    # Verify that every call to a user-defined function in each retained body
    # points to a retained definition. Overloads are kept together by name.
    original_function_names = set(definitions_by_name)
    unused = [function for function in functions if function["name"] not in reachable]
    for function in sorted(unused, key=lambda value: value["start"], reverse=True):
        source = source[:function["start"]] + source[function["end"]:]

    # Remove orphaned forward declarations as well. Prototypes for retained
    # functions remain in their original positions to preserve declaration order.
    for prototype in sorted(_parse_glsl_function_prototypes(source),
                             key=lambda value: value["start"], reverse=True):
        if prototype["name"] not in reachable:
            source = source[:prototype["start"]] + source[prototype["end"]:]

    remaining_functions = _parse_glsl_function_definitions(source)
    remaining_names = {function["name"] for function in remaining_functions}
    missing_reachable = sorted(reachable - remaining_names)
    if missing_reachable:
        raise RuntimeError(f"GLSL dependency compiler removed reachable definitions: {missing_reachable}")
    if sum(function["name"] == "main" for function in remaining_functions) != 1:
        raise RuntimeError("GLSL dependency compiler must emit exactly one main() definition.")

    missing_calls = set()
    for function in remaining_functions:
        body_tokens = _glsl_tokens(source[function["body_start"]:function["body_end"]])
        for index, item in enumerate(body_tokens[:-1]):
            name = item[0]
            if (name in original_function_names
                    and body_tokens[index + 1][0] == "("
                    and name not in remaining_names):
                missing_calls.add(name)
    if missing_calls:
        raise RuntimeError(
            "GLSL dependency compiler left calls without definitions: "
            + ", ".join(sorted(missing_calls))
        )

    report = {
        "variant": variant,
        "functions_before": len(functions),
        "functions_after": len(remaining_functions),
        "functions_removed": len(unused),
        "prototypes_after": len(_parse_glsl_function_prototypes(source)),
        "reachable_function_names": tuple(sorted(remaining_names)),
        "removed_tail_statements": removed_tail_statements,
        "source_chars": len(source),
    }
    return source, report


def compile_glsl_variant_dependencies(source: str, variant: str, object_mode: int, known_constants=None):
    """Specialize fixed scene/pass branches, then emit their transitive dependencies."""
    global _GLSL_DEPENDENCY_LAST_REPORT
    source, branch_count = _prune_object_mode_if_statements(source, object_mode, known_constants)
    source, report = _compile_glsl_function_dependencies(source, variant)
    report["object_mode_branches_pruned"] = branch_count
    _GLSL_DEPENDENCY_LAST_REPORT = report
    return source




# Named groups are retained for explicit component-ablation benchmarks and
# diagnostics. Normal scene variants are now generated by the dependency compiler
# below: unused family function definitions are removed completely, not stubbed.
FRACTAL_ONLY_FUNCTIONS = {
    "quaternionSquare", "quaternionSquareJacobian", "escapeThresholdSquared",
    "initializeQuaternionOrbit", "testFractalLimit", "testFractal",
    "testFractalWithDistance", "testFractalLimitSparse", "analyzeFractalOrbitData",
    "cacheFractalOrbitData", "fractalOrbitCacheMatches", "smoothOrbitValue",
    "orbitNormalFromJacobian", "cacheFractalNormalFromJacobian",
    "ghostEscapePalette", "artisticFractalPalette", "insideSet", "insideSetSparse",
}
MENGER_ONLY_FUNCTIONS = {
    "mengerCellAt", "mengerIsSolid", "intersectMengerBounds", "mengerCellExit",
    "traceMengerBoundary", "traceMengerReflectionPath",
}
PRIMITIVE_ONLY_FUNCTIONS = {
    "primitiveShellDistance", "primitiveShellBoundRadius", "geometrySignedDistance",
    "geometrySurfaceNormalOutward", "primitiveShellNormalOutward", "marchGeometryBoundary",
}
MULTI_ONLY_FUNCTIONS = {
    "closestSceneObjectIndex", "sceneObjectTint", "sceneObjectMaterialMode",
    "sceneObjectRoughness", "sceneObjectIor", "sceneObjectTransmission",
    "sceneObjectReflectionStrength", "addSphereBoundaryCandidates",
    "addBoxBoundaryCandidates", "traceOneScenePrimitive", "traceSimpleSceneRay",
}

SHADER_ABLATION_GROUPS = {
    "fractal_orbit": FRACTAL_ONLY_FUNCTIONS,
    "distance_estimation": {"testFractalWithDistance", "testFractalLimitSparse", "quaternionSquareJacobian"},
    "surface_normals": {"estimateNormal", "estimateGlassNormal", "insideSetSparse"},
    "shadows": {"shadowVisibility"},
    "primitive_geometry": PRIMITIVE_ONLY_FUNCTIONS,
    "menger_dda": MENGER_ONLY_FUNCTIONS,
    "multi_object": MULTI_ONLY_FUNCTIONS,
    "reflection": {"traceFractalForFloorReflection", "traceMultiSceneReflectionPath", "traceMengerReflectionPath"},
    "glass_transmission": {"traceMultiSceneTransmissionPath", "traceGlassTransmission"},
}

# Human-readable dependency manifest used by diagnostics and future module extraction.
SHADER_FAMILY_DEPENDENCIES = {
    "fractal": ("common_4d_math", "camera_rays", "fractal_orbit", "fractal_distance",
                "fractal_surface", "lighting", "optional_optics"),
    "primitive": ("common_4d_math", "camera_rays", "primitive_intersections",
                  "primitive_normals", "lighting", "optional_optics"),
    "menger": ("common_4d_math", "camera_rays", "menger_dda", "cell_normals",
               "lighting", "optional_optics"),
    "multi": ("common_4d_math", "camera_rays", "primitive_intersections",
              "scene_object_materials", "lighting", "optional_optics"),
    "complex_graph": ("complex_arithmetic", "complex_dual_jacobian", "graph_distance", "graph_normals", "lighting"),
}


def _base_shader_variant(variant: str) -> str:
    return "scene_complex_graph" if variant.startswith("scene_complex_graph_") else variant


def _inject_complex_graph_expression(source: str) -> str:
    return source.replace("__COMPLEX_GRAPH_EXPRESSION_BODY__", COMPLEX_GRAPH_GLSL_BODY)


def shader_family_for_variant(variant: str) -> str:
    variant = _base_shader_variant(variant)
    if variant == "scene_complex_graph":
        return "complex_graph"
    if variant in ("default", "fractal_floor_reflect"):
        return "fractal"
    if variant in ("scene_sphere", "scene_cube", "scene_torus"):
        return "primitive"
    if variant in ("scene_menger", "menger_reflect", "menger_glass"):
        return "menger"
    if variant in ("scene_multi", "multi_reflect", "multi_glass", "multi_scene_optics"):
        return "multi"
    raise ValueError(f"Unknown shader variant: {variant}")


def fragment_shader_for_variant(variant: str, disabled_components=(), pass_kind: str = "forward") -> str:
    """Generate a standalone scene-family fragment shader by dependency slicing.

    The ordinary build contains only function definitions reachable from main()
    after the scene's object mode is fixed. There are no placeholder or inactive-
    family function bodies. Shared uniforms, global render state and output layouts
    remain stable so the existing Python uniform uploader and G-buffer pipeline
    continue to use the same interface.

    ``disabled_components`` is reserved for explicit diagnostic ablations. In that
    case, the requested component functions are intentionally stubbed before the
    dependency pass; normal rendering never uses this path.
    """
    variant = _base_shader_variant(variant)
    allowed = {
        "default", "scene_sphere", "scene_cube", "scene_torus", "scene_menger", "scene_multi",
        "scene_complex_graph", "fractal_floor_reflect", "multi_reflect", "menger_reflect", "multi_glass", "menger_glass", "multi_scene_optics",
    }
    if variant not in allowed:
        raise ValueError(f"Unknown shader variant: {variant}")
    if pass_kind not in ("forward", "gbuffer"):
        raise ValueError(f"Unknown scene pass kind: {pass_kind}")

    shader = _inject_complex_graph_expression(FRAGMENT_SHADER)
    family = shader_family_for_variant(variant)
    unknown_components = set(disabled_components) - set(SHADER_ABLATION_GROUPS)
    if unknown_components:
        raise ValueError(f"Unknown shader ablation components: {sorted(unknown_components)}")
    for component in disabled_components:
        # This is an explicit benchmark-only ablation, not a normal scene-family
        # build. Dependency slicing below removes all other unreachable functions.
        shader = _stub_glsl_function_bodies(shader, SHADER_ABLATION_GROUPS[component])

    family_modes = {
        "default": 0, "fractal_floor_reflect": 0,
        "scene_sphere": 1, "scene_cube": 2, "scene_torus": 3, "scene_complex_graph": 6,
        "scene_menger": 4, "menger_reflect": 4, "menger_glass": 4,
        "scene_multi": 5, "multi_reflect": 5, "multi_glass": 5, "multi_scene_optics": 5,
    }
    object_mode_constant = family_modes[variant]
    token = "uniform int uObjectMode;"
    if token not in shader:
        raise RuntimeError("Could not specialize uObjectMode in scene-family shader variant.")
    shader = shader.replace(token, f"const int uObjectMode = {object_mode_constant};", 1)

    def remove_marked_region(text: str, begin: str, end: str) -> str:
        start = text.index(begin)
        finish = text.index(end, start) + len(end)
        return text[:start] + text[finish:]

    # Remove optional secondary path implementations before resolving dependencies.
    if variant != "fractal_floor_reflect":
        shader = remove_marked_region(shader, "// FRACTAL_FLOOR_REFLECTION_HELPER_BEGIN", "// FRACTAL_FLOOR_REFLECTION_HELPER_END")
        shader = remove_marked_region(shader, "// FRACTAL_FLOOR_REFLECTION_DISPATCH_BEGIN", "// FRACTAL_FLOOR_REFLECTION_DISPATCH_END")

    if variant not in ("multi_reflect", "multi_scene_optics"):
        shader = remove_marked_region(shader, "// MULTI_REFLECTION_HELPER_BEGIN", "// MULTI_REFLECTION_HELPER_END")
        shader = remove_marked_region(shader, "// FLOOR_MULTI_REFLECTION_DISPATCH_BEGIN", "// FLOOR_MULTI_REFLECTION_DISPATCH_END")
    if variant != "menger_reflect":
        shader = remove_marked_region(shader, "// FLOOR_MENGER_REFLECTION_DISPATCH_BEGIN", "// FLOOR_MENGER_REFLECTION_DISPATCH_END")
        shader = remove_marked_region(shader, "// MENGER_REFLECTION_HELPER_BEGIN", "// MENGER_REFLECTION_HELPER_END")
    if variant not in ("scene_sphere", "scene_cube", "scene_torus", "scene_complex_graph"):
        shader = remove_marked_region(shader, "// PRIMITIVE_REFLECTION_DISPATCH_BEGIN", "// PRIMITIVE_REFLECTION_DISPATCH_END")

    if variant not in ("multi_glass", "multi_scene_optics"):
        shader = remove_marked_region(shader, "// MULTI_TRANSMISSION_HELPER_BEGIN", "// MULTI_TRANSMISSION_HELPER_END")
        glass_dispatch = (
            "    if (uObjectMode == 5 && uMultiBounceEnabled != 0)\n"
            "        return traceMultiSceneTransmissionPath(entryPoint, incidentDirection, outwardEntryNormal, ior, roughness, transmission, glassTint, pathFound);\n"
        )
        shader = shader.replace(glass_dispatch, "", 1)

    if variant == "menger_reflect":
        call_marker = "environment = traceMultiSceneReflectionPath("
        if call_marker not in shader:
            raise RuntimeError("Could not locate the Menger reflection helper dispatch.")
        shader = shader.replace(call_marker, "environment = traceMengerReflectionPath(", 1)

    if variant in (
        "default", "scene_sphere", "scene_cube", "scene_torus", "scene_menger",
        "scene_multi", "fractal_floor_reflect", "multi_glass", "menger_glass",
    ):
        reflective_call = (
            "            if (uMultiBounceEnabled != 0 && surfaceMaterialMode != 3)\n"
            "            {\n"
            "                // REFLECTION_VARIANT_CALL_BEGIN\n"
            "                environment = traceMultiSceneReflectionPath(\n"
            "                    secondaryOrigin, reflectedDirection, roughness, uMaxOpticalBounces\n"
            "                );\n"
            "                // REFLECTION_VARIANT_CALL_END\n"
            "            }\n"
            "            else if (uObjectMode == 5)\n"
            "            {"
        )
        if reflective_call not in shader:
            raise RuntimeError("Could not locate optional multi-bounce reflection dispatch.")
        shader = shader.replace(reflective_call, "            if (uObjectMode == 5)\n            {", 1)

    # Compile the primary G-buffer and legacy-forward paths as separate programs.
    # This removes the inactive rendering path before dependency analysis, rather
    # than relying on the driver to optimize a uniform-controlled branch.
    pass_value = 1 if pass_kind == "gbuffer" else 0
    pass_uniform = "uniform int uGBufferPass; // 0 legacy forward, 1 primary-hit G-buffer capture"
    if pass_uniform not in shader:
        raise RuntimeError("Could not locate uGBufferPass declaration for compile-time specialization.")
    shader = shader.replace(pass_uniform, f"const int uGBufferPass = {pass_value};", 1)

    # Resolve constant scene-mode/pass branches first, then emit only reachable
    # function definitions. Shadow visibility is deliberately not reachable from
    # the G-buffer main; it lives in its own program generated below.
    shader = compile_glsl_variant_dependencies(
        shader, variant, object_mode_constant, known_constants={"uGBufferPass": pass_value}
    )
    report = dict(_GLSL_DEPENDENCY_LAST_REPORT)
    report["pass_kind"] = pass_kind
    report["variant"] = variant
    globals()["_GLSL_DEPENDENCY_LAST_REPORT"] = report
    if pass_kind == "gbuffer" and "shadowVisibility" in report.get("reachable_function_names", ()):
        raise RuntimeError("Primary G-buffer shader unexpectedly retained shadowVisibility().")
    return shader




# -----------------------------------------------------------------------------
# Independent shadow / reflection / refraction shader sources
# -----------------------------------------------------------------------------

def _variant_object_mode(variant: str) -> int:
    variant = _base_shader_variant(variant)
    return {
        "default": 0, "fractal_floor_reflect": 0,
        "scene_sphere": 1, "scene_cube": 2, "scene_torus": 3, "scene_complex_graph": 6,
        "scene_menger": 4, "menger_reflect": 4, "menger_glass": 4,
        "scene_multi": 5, "multi_reflect": 5, "multi_glass": 5, "multi_scene_optics": 5,
    }[variant]


def _replace_fragment_main(source: str, main_source: str) -> str:
    mains = [item for item in _parse_glsl_function_definitions(source) if item["name"] == "main"]
    if len(mains) != 1:
        raise RuntimeError(f"Expected one main() while generating pass shader, found {len(mains)}")
    item = mains[0]
    return source[:item["start"]] + main_source.strip() + source[item["end"]:]


def shadow_pass_fragment_shader(variant: str) -> str:
    """Build a dedicated shadow-ray program that reads primary G-buffer hits."""
    source = _inject_complex_graph_expression(FRAGMENT_SHADER)
    source = source.replace(
        "layout(location = 0) out vec4 FragColor;",
        "layout(location = 0) out vec4 FragColor;\nuniform sampler2D uShadowPosition;\nuniform sampler2D uShadowNormal;\nuniform sampler2D uShadowMaterial;",
        1,
    )
    for declaration in (
        "layout(location = 1) out vec4 GBufferPositionOutput;\n",
        "layout(location = 2) out vec4 GBufferNormalOutput;\n",
        "layout(location = 3) out vec4 GBufferMaterialOutput;\n",
        "layout(location = 4) out vec4 GBufferAuxOutput;\n",
    ):
        source = source.replace(declaration, "", 1)
    mode = _variant_object_mode(variant)
    source = source.replace("uniform int uObjectMode; // 0 fractal, 1 sphere shell, 2 cube shell, 3 torus shell, 4 Menger, 5 multi-object scene, 6 complex function graph",
                            f"const int uObjectMode = {mode};", 1)
    custom_main = r"""
void main()
{
    vec2 uv = gl_FragCoord.xy / max(uResolution, vec2(1.0));
    vec4 material = texture(uShadowMaterial, uv);
    float visibility = 1.0;
    // -1 background and -3 emissive light are not shadow receivers.
    if (material.x > -0.5 || (material.x < -1.5 && material.x > -2.5))
    {
        bool floorHit = material.x < -1.5;
        bool shadowsAllowed = (uEnableShadows != 0)
            && (!floorHit || uFloorShadowsEnabled != 0);
        vec4 point = texture(uShadowPosition, uv);
        vec4 normal = normalize(texture(uShadowNormal, uv));
        vec4 toLight = uLightPosition - point;
        if (shadowsAllowed && dot(normal, toLight) > 0.0)
            visibility = shadowVisibility(point, normal);
    }
    FragColor = vec4(visibility, visibility, visibility, 1.0);
}
"""
    source = _replace_fragment_main(source, custom_main)
    source = compile_glsl_variant_dependencies(source, f"shadow_{variant}", mode)
    report = dict(_GLSL_DEPENDENCY_LAST_REPORT)
    # The shadow program must have the actual shadow implementation and must not
    # retain the primary ray-march main path.
    names = {item["name"] for item in _parse_glsl_function_definitions(source)}
    if "shadowVisibility" not in names or "renderScene" in names:
        raise RuntimeError("Shadow pass dependency extraction did not isolate shadowVisibility().")
    return source


def fractal_de_reflection_fragment_shader(include_floor: bool = True) -> str:
    """Build a compact G-buffer reflection pass that traces fractal hits with DE.

    When the floor is disabled, use a smaller fractal-only secondary tracer so
    floor intersection/shading routines are not linked into the reflection pass.
    When the floor is enabled, reuse the existing floor-aware bounded tracer.
    Both paths reuse the renderer's exact distance estimator and 4D normal code.
    """
    source = FRAGMENT_SHADER
    source = source.replace(
        "layout(location = 0) out vec4 FragColor;",
        "layout(location = 0) out vec4 FragColor;\n"
        "uniform sampler2D uGAlbedoDepth;\n"
        "uniform sampler2D uGPosition;\n"
        "uniform sampler2D uGNormal;\n"
        "uniform sampler2D uGMaterial;\n"
        "uniform sampler2D uGAux;",
        1,
    )
    for declaration in (
        "layout(location = 1) out vec4 GBufferPositionOutput;\n",
        "layout(location = 2) out vec4 GBufferNormalOutput;\n",
        "layout(location = 3) out vec4 GBufferMaterialOutput;\n",
        "layout(location = 4) out vec4 GBufferAuxOutput;\n",
    ):
        source = source.replace(declaration, "", 1)
    mode_declaration = (
        "uniform int uObjectMode; // 0 fractal, 1 sphere shell, 2 cube shell, "
        "3 torus shell, 4 Menger, 5 multi-object scene"
    )
    if mode_declaration not in source:
        raise RuntimeError("Could not specialize the fractal DE reflection shader to Fractal mode.")
    source = source.replace(mode_declaration, "const int uObjectMode = 0;", 1)

    if include_floor:
        trace_function = "traceFractalForFloorReflection"
        floor_branch = r"""
    // Floor materials are encoded as category -2. The same DE tracer can
    // follow the reflected ray from the floor back into the fractal.
    else if (material.x < -1.5 && material.x > -2.5)
    {
        int floorMode = int(floor(material.z + 0.5));
        if (floorMode != 0 && aux.x > 1e-4)
        {
            vec4 point = texture(uGPosition, uv);
            vec4 normal = vec4(0.0, 1.0, 0.0, 0.0);
            vec4 incident = normalize(point - uCameraPosition);
            vec4 reflectedDirection = normalize(reflect(incident, normal));
            traceFractalForFloorReflection(
                point + normal * 0.012, reflectedDirection, uMaxDistance, reflectedColor
            );
        }
    }
"""
        trace_code = ""
    else:
        trace_function = "traceFractalSurfaceReflection"
        floor_branch = ""
        trace_code = r"""
// Resolve non-fractal scene objects reached by a secondary ray. These objects
// are intentionally absent from primary rays behind the camera, but they must
// still appear in a mirror: the observer sphere and visible light sphere are
// valid secondary-ray targets even when the floor is disabled.
vec3 traceFractalSecondarySceneTerminal(vec4 rayOrigin, vec4 rayDirection,
                                        float roughness)
{
    float userT = intersectUserSphere(rayOrigin, rayDirection);
    float sunT = intersectLightSphere(rayOrigin, rayDirection);
    if (userT >= 0.0 && userT <= uMaxDistance
        && (sunT < 0.0 || userT <= sunT))
        return shadeUserSphere(rayOrigin + rayDirection * userT);
    if (sunT >= 0.0 && sunT <= uMaxDistance)
        return shadeLightSphere(rayOrigin + rayDirection * sunT);
    return sampleStudioEnvironment(rayDirection, roughness);
}

// Fractal-only reflection tracer used when the floor is disabled. It performs
// DE-controlled marching, 4D normal estimation and bounded material reflection
// stacking, while retaining camera-sphere and sun intersections for secondary rays.
vec3 traceFractalSurfaceReflection(vec4 rayOrigin, vec4 rayDirection)
{
    vec3 radiance = vec3(0.0);
    float throughput = 1.0;
    vec4 origin = rayOrigin;
    vec4 direction = normalize(rayDirection);
    float roughness = clamp(uMaterialRoughness, 0.0, 1.0);
    // The primary G-buffer promotes Standard + Metallic Enabled to material
    // class 1. Keep the secondary tracer in sync with that per-pixel decision.
    int reflectionMaterialMode = (uMaterialMode == 0 && uMetallicEnabled != 0)
        ? 1 : uMaterialMode;
    int bounceLimit = (uMultiBounceEnabled != 0)
        ? clamp(uMaxOpticalBounces, 1, 16) : 1;

    for (int bounce = 0; bounce < 16; ++bounce)
    {
        if (bounce >= bounceLimit || throughput < 0.004) break;
        float sphereB = dot(origin, direction);
        float discriminant = sphereB * sphereB
            - (dot(origin, origin) - uBoundRadius * uBoundRadius);
        if (discriminant < 0.0)
            return radiance + throughput
                * traceFractalSecondarySceneTerminal(origin, direction, roughness);

        float root = sqrt(discriminant);
        float travel = max(-sphereB - root, 0.003);
        float travelEnd = min(-sphereB + root, uMaxDistance);
        if (!clipRayByDivider(origin, direction, travel, travelEnd) || travelEnd <= travel)
            return radiance + throughput
                * traceFractalSecondarySceneTerminal(origin, direction, roughness);
        // A secondary object can lie in front of the fractal's bounding sphere.
        float userBeforeFractal = intersectUserSphere(origin, direction);
        float sunBeforeFractal = intersectLightSphere(origin, direction);
        if (userBeforeFractal >= 0.0 && userBeforeFractal <= uMaxDistance
            && userBeforeFractal < travel
            && (sunBeforeFractal < 0.0 || userBeforeFractal <= sunBeforeFractal))
            return radiance + throughput
                * shadeUserSphere(origin + direction * userBeforeFractal);
        if (sunBeforeFractal >= 0.0 && sunBeforeFractal <= uMaxDistance
            && sunBeforeFractal < travel)
            return radiance + throughput
                * shadeLightSphere(origin + direction * sunBeforeFractal);

        int sampleLimit = min(max(uMaxSteps, 1), 192);
        int fastIterationLimit = min(uMaxIteration, max(96, min(uShadingIterationLimit, 192)));
        vec4 hitPoint = vec4(0.0);
        bool found = false;
        for (int sampleIndex = 0; sampleIndex < 192; ++sampleIndex)
        {
            if (sampleIndex >= sampleLimit || travel > travelEnd) break;
            vec4 candidate = origin + direction * travel;
            float estimatedDistance = 0.0;
            int escapeIteration = (uDistanceEstimationEnabled != 0)
                ? testFractalWithDistance(candidate, fastIterationLimit, estimatedDistance)
                : testFractalLimit(candidate, fastIterationLimit);
            if (escapeIteration < 0)
            {
                int verifiedIteration = (fastIterationLimit >= uMaxIteration)
                    ? -1 : testFractal(candidate);
                if (verifiedIteration < 0)
                {
                    hitPoint = candidate;
                    found = true;
                    break;
                }
                escapeIteration = verifiedIteration;
            }
            float marchStep = max(uStepSize,
                exp2(-2.0 * float(escapeIteration)) / 2.60156715341);
            if (uDistanceEstimationEnabled != 0
                && estimatedDistance > 0.0
                && !isnan(estimatedDistance) && !isinf(estimatedDistance))
            {
                float deMinStep = clamp(min(max(uStepSize, 0.001),
                                            estimatedDistance * 0.10), 0.001, 0.02);
                marchStep = clamp(estimatedDistance * 0.35, deMinStep, 0.075);
            }
            else
            {
                marchStep = clamp(marchStep, max(uStepSize, 0.0025), 0.075);
            }
            travel += marchStep * max(uPreviewStepScale, 1.0);
        }

        if (!found)
            return radiance + throughput
                * traceFractalSecondarySceneTerminal(origin, direction, roughness);

        // If a visible secondary object is nearer than the fractal hit, it wins.
        float userHitT = intersectUserSphere(origin, direction);
        float sunHitT = intersectLightSphere(origin, direction);
        if (userHitT >= 0.0 && userHitT <= uMaxDistance && userHitT < travel
            && (sunHitT < 0.0 || userHitT <= sunHitT))
            return radiance + throughput * shadeUserSphere(origin + direction * userHitT);
        if (sunHitT >= 0.0 && sunHitT <= uMaxDistance && sunHitT < travel)
            return radiance + throughput * shadeLightSphere(origin + direction * sunHitT);

        vec4 normal = normalize(-estimateNormal(hitPoint));
        if (dot(normal, direction) > 0.0) normal = -normal;
        vec4 toLightVector = uLightPosition - hitPoint;
        float lightDistance = length(toLightVector);
        vec4 lightDirection = toLightVector / max(lightDistance, 1e-5);
        float diffuse = max(dot(normal, lightDirection), 0.0);
        if (uDividerEnabled != 0 && !pointIsKept(uLightPosition)) diffuse = 0.0;
        float visibility = 1.0;
        if (uEnableShadows != 0 && diffuse > 0.0)
            visibility = shadowVisibility(hitPoint, normal);
        float attenuation = 1.0 / (1.0 + 0.04 * lightDistance * lightDistance);
        vec3 localColor = fractalAlbedoAt(hitPoint)
            * (0.18 + 0.82 * diffuse * visibility) * attenuation;

        float ior = max(uMaterialIor, 1.001);
        float f0 = pow((ior - 1.0) / (ior + 1.0), 2.0);
        float cosineView = clamp(-dot(direction, normal), 0.0, 1.0);
        float fresnel = f0 + (1.0 - f0) * pow(1.0 - cosineView, 5.0);
        float reflectance = 0.0;
        if (reflectionMaterialMode == 4)
            reflectance = clamp(uMetallicReflectionStrength / 3.0, 0.0, 1.0);
        else if (reflectionMaterialMode == 1)
            reflectance = clamp((0.38 + 0.48 * fresnel)
                * uMetallicReflectionStrength * 0.55, 0.0, 0.94);
        else if (reflectionMaterialMode == 2)
            reflectance = clamp(fresnel * uMetallicReflectionStrength, 0.0, 0.90);
        else if (reflectionMaterialMode == 3)
            reflectance = clamp(mix(fresnel, 0.22, clamp(uMaterialTransmission, 0.0, 1.0)), 0.02, 0.82);

        radiance += throughput * localColor * (1.0 - reflectance);
        throughput *= reflectance;
        if (reflectionMaterialMode == 0 || throughput < 0.004)
            return radiance + throughput * sampleStudioEnvironment(direction, roughness);

        vec4 reflectedDirection = normalize(reflect(direction, normal));
        roughness = clamp(max(roughness, uMaterialRoughness), 0.0, 1.0);
        origin = hitPoint + normal * 0.0035 + reflectedDirection * 0.0035;
        direction = reflectedDirection;
    }
    return radiance + throughput * sampleStudioEnvironment(direction, roughness);
}
"""

    if trace_code:
        mains = [item for item in _parse_glsl_function_definitions(source) if item["name"] == "main"]
        if len(mains) != 1:
            raise RuntimeError("Could not locate the base main() while adding the floorless DE tracer.")
        main_start = mains[0]["start"]
        source = source[:main_start] + trace_code + "\n" + source[main_start:]

    custom_main = f"""
void main()
{{
    vec2 uv = gl_FragCoord.xy / max(uResolution, vec2(1.0));
    vec4 albedoDepth = texture(uGAlbedoDepth, uv);
    vec4 material = texture(uGMaterial, uv);
    vec4 aux = texture(uGAux, uv);
    vec3 reflectedColor = vec3(0.0);
    if (material.x > -0.5)
    {{
        int mode = int(floor(material.x + 0.5));
        if ((mode == 1 || mode == 2 || mode == 3 || mode == 4) && aux.x > 1e-5)
        {{
            vec4 point = texture(uGPosition, uv);
            vec4 normal = normalize(texture(uGNormal, uv));
            vec4 incident = normalize(point - uCameraPosition);
            if (dot(normal, incident) > 0.0) normal = -normal;
            vec4 reflectedDirection = normalize(reflect(incident, normal));
            {trace_function}(
                point + normal * 0.012, reflectedDirection, uMaxDistance, reflectedColor
            );
        }}
    }}
{floor_branch}
    FragColor = vec4(max(reflectedColor, vec3(0.0)), albedoDepth.a);
}}
"""
    if not include_floor:
        # The floorless tracer returns vec3 directly, unlike the floor-aware
        # out-parameter helper. Adjust the generated primary-surface call.
        custom_main = custom_main.replace(
            "traceFractalSurfaceReflection(\n                point + normal * 0.012, reflectedDirection, uMaxDistance, reflectedColor\n            );",
            "reflectedColor = traceFractalSurfaceReflection(\n                point + normal * 0.012, reflectedDirection\n            );",
        )
    source = _replace_fragment_main(source, custom_main)
    source = compile_glsl_variant_dependencies(source, "fractal_de_reflection", 0)
    names = {item["name"] for item in _parse_glsl_function_definitions(source)}
    expected_trace = "traceFractalForFloorReflection" if include_floor else "traceFractalSurfaceReflection"
    if expected_trace not in names or "renderScene" in names:
        raise RuntimeError("Fractal DE reflection dependency slicing did not isolate the secondary ray tracer.")
    return source


_OPTICAL_HELPER_HEADER = None

def _optical_helper_header() -> str:
    global _OPTICAL_HELPER_HEADER
    if _OPTICAL_HELPER_HEADER is None:
        mains = [item for item in _parse_glsl_function_definitions(GBUFFER_OPTICAL_FRAGMENT_SHADER)
                 if item["name"] == "main"]
        if len(mains) != 1:
            raise RuntimeError("Could not isolate optical helper section.")
        _OPTICAL_HELPER_HEADER = GBUFFER_OPTICAL_FRAGMENT_SHADER[:mains[0]["start"]]
    return _OPTICAL_HELPER_HEADER


GBUFFER_REFLECTION_FRAGMENT_SHADER = _optical_helper_header() + r"""
void main()
{
    vec2 uv = gl_FragCoord.xy / max(uResolution, vec2(1.0));
    vec4 albedoDepth = texture(uGAlbedoDepth, uv);
    vec4 material = texture(uGMaterial, uv);
    vec4 aux = texture(uGAux, uv);
    vec3 reflectedColor = vec3(0.0);
    if (material.x > -0.5)
    {
        int mode = int(floor(material.x + 0.5));
        if ((mode == 1 || mode == 2 || mode == 3 || mode == 4) && aux.x > 1e-5)
        {
            vec4 point = texture(uGPosition, uv);
            vec4 normal = normalize(texture(uGNormal, uv));
            vec4 incident = normalize(point - uCameraPosition);
            if (dot(normal, incident) > 0.0) normal = -normal;
            vec4 reflectedDirection = normalize(reflect(incident, normal));
            reflectedColor = secondaryReflectionStack(point + normal * 0.012, reflectedDirection,
                                                        clamp(material.y, 0.0, 1.0));
        }
    }
    else if (material.x < -1.5 && material.x > -2.5)
    {
        int floorMode = int(floor(material.z + 0.5));
        if (floorMode != 0 && aux.x > 1e-4)
        {
            vec4 point = texture(uGPosition, uv);
            vec4 normal = vec4(0.0, 1.0, 0.0, 0.0);
            vec4 incident = normalize(point - uCameraPosition);
            vec4 reflectedDirection = normalize(reflect(incident, normal));
            reflectedColor = secondaryReflectionStack(point + normal * 0.012, reflectedDirection,
                                                        clamp(material.y, 0.0, 1.0));
        }
    }
    FragColor = vec4(max(reflectedColor, vec3(0.0)), albedoDepth.a);
}
"""

GBUFFER_REFRACTION_FRAGMENT_SHADER = _optical_helper_header() + r"""
void main()
{
    vec2 uv = gl_FragCoord.xy / max(uResolution, vec2(1.0));
    vec4 albedoDepth = texture(uGAlbedoDepth, uv);
    vec4 material = texture(uGMaterial, uv);
    vec3 transmittedColor = vec3(0.0);
    if (material.x > -0.5 && int(floor(material.x + 0.5)) == 3)
    {
        vec4 point = texture(uGPosition, uv);
        vec4 normal = normalize(texture(uGNormal, uv));
        vec4 incident = normalize(point - uCameraPosition);
        if (dot(normal, incident) > 0.0) normal = -normal;
        float ior = max(material.z, 1.001);
        vec4 transmittedDirection = refract(incident, normal, 1.0 / ior);
        if (dot(transmittedDirection, transmittedDirection) < 1e-8)
            transmittedDirection = reflect(incident, normal);
        transmittedColor = secondaryRadiance(point - normal * 0.012, transmittedDirection,
                                              clamp(material.y, 0.0, 1.0));
        float transmission = clamp(material.w, 0.0, 1.0);
        transmittedColor *= mix(vec3(1.0), texture(uGAlbedoDepth, uv).rgb,
                                0.18 + 0.22 * (1.0 - transmission));
    }
    FragColor = vec4(max(transmittedColor, vec3(0.0)), albedoDepth.a);
}
"""

GBUFFER_FINAL_COMPOSITE_FRAGMENT_SHADER = r"""#version 330 core
out vec4 FragColor;
uniform sampler2D uGAlbedoDepth;
uniform sampler2D uGPosition;
uniform sampler2D uGNormal;
uniform sampler2D uGMaterial;
uniform sampler2D uGAux;
uniform sampler2D uLightingTexture;
uniform vec4 uCameraPosition;
uniform sampler2D uReflectionTexture;
uniform sampler2D uRefractionTexture;
uniform vec2 uResolution;
uniform int uReflectionEnabled;
uniform int uRefractionEnabled;
uniform float uExposureEV;
uniform float uCameraContrast;
uniform float uCameraSaturation;
uniform float uLensVignette;
uniform int uToneMapping;
void main()
{
    vec2 uv = gl_FragCoord.xy / max(uResolution, vec2(1.0));
    vec4 albedoDepth = texture(uGAlbedoDepth, uv);
    vec4 material = texture(uGMaterial, uv);
    vec4 aux = texture(uGAux, uv);
    vec3 color = texture(uLightingTexture, uv).rgb;
    vec3 reflected = (uReflectionEnabled != 0) ? texture(uReflectionTexture, uv).rgb : vec3(0.0);
    vec3 transmitted = (uRefractionEnabled != 0) ? texture(uRefractionTexture, uv).rgb : color;
    if (material.x > -0.5)
    {
        int mode = int(floor(material.x + 0.5));
        float roughness = clamp(material.y, 0.0, 1.0);
        float ior = max(material.z, 1.001);
        float reflectionStrength = clamp(aux.x, 0.0, 3.0);
        vec4 point = texture(uGPosition, uv);
        vec4 normal = normalize(texture(uGNormal, uv));
        vec4 incident = normalize(point - uCameraPosition);
        if (dot(normal, incident) > 0.0) normal = -normal;
        float nDotV = clamp(dot(normal, -incident), 0.0, 1.0);
        float f0 = pow((ior - 1.0) / (ior + 1.0), 2.0);
        float fresnel = f0 + (1.0 - f0) * pow(1.0 - nDotV, 5.0);
        if (uReflectionEnabled != 0 && mode == 1)
        {
            float amount = clamp((0.28 + 0.55 * fresnel) * reflectionStrength, 0.0, 0.96);
            color = mix(color, reflected * mix(vec3(0.92, 0.95, 1.0), albedoDepth.rgb, 0.78), amount);
        }
        else if (uReflectionEnabled != 0 && mode == 2)
        {
            color = mix(color, reflected, clamp(fresnel * reflectionStrength, 0.0, 0.90));
        }
        else if (mode == 3)
        {
            float reflectionWeight = clamp((reflectionStrength / 3.0)
                * mix(fresnel, 0.92, reflectionStrength / 3.0), 0.0, 0.92);
            color = (uRefractionEnabled != 0) ? transmitted : color;
            if (uReflectionEnabled != 0)
                color = mix(color, reflected, reflectionWeight);
        }
        else if (uReflectionEnabled != 0 && mode == 4)
        {
            float amount = clamp(reflectionStrength / 3.0, 0.0, 1.0);
            color = mix(color, reflected * albedoDepth.rgb, amount);
        }
    }
    else if (material.x < -1.5 && material.x > -2.5 && uReflectionEnabled != 0)
    {
        int floorMode = int(floor(material.z + 0.5));
        float amount = clamp(aux.x / 3.0, 0.0, 1.0);
        if (floorMode == 2) color = mix(color, reflected * albedoDepth.rgb, amount);
        else if (floorMode != 0)
            color = mix(color, reflected * mix(vec3(0.70), albedoDepth.rgb, 0.72), amount * 0.86);
    }
    color *= exp2(uExposureEV);
    float luminance = dot(color, vec3(0.2126, 0.7152, 0.0722));
    color = mix(vec3(luminance), color, uCameraSaturation);
    color = max((color - vec3(0.18)) * uCameraContrast + vec3(0.18), vec3(0.0));
    if (uToneMapping == 1) color = color / (vec3(1.0) + color);
    else if (uToneMapping == 2)
        color = clamp((color * (2.51 * color + 0.03)) / (color * (2.43 * color + 0.59) + 0.14), 0.0, 1.0);
    if (uLensVignette > 1e-6)
    {
        vec2 screen = (uv * 2.0 - 1.0) * vec2(uResolution.x / max(uResolution.y, 1.0), 1.0);
        float cornerRadius = length(screen) / max(length(vec2(uResolution.x / max(uResolution.y, 1.0), 1.0)), 1e-5);
        color *= 1.0 - uLensVignette * smoothstep(0.25, 1.0, cornerRadius);
    }
    FragColor = vec4(max(color, vec3(0.0)), albedoDepth.a);
}
"""

def select_shader_variant(object_mode: str, material_mode: str, multi_bounce: bool) -> str:
    """Select the smallest shader variant that supports the scene's active optics.

    Multi-object scenes can contain independent materials, so inspect the scene
    material assignments and include both paths only when Glass and reflective
    objects are both present. This avoids building the largest variant for an
    all-Standard scene merely because multi-bounce is enabled by default.
    """
    if object_mode == "Complex Function Graph":
        digest = hashlib.sha256(COMPLEX_FUNCTION_EXPRESSION.encode("utf-8")).hexdigest()[:12]
        return f"scene_complex_graph_{digest}"
    floor_reflection_active = (
        FLOOR_ENABLED
        and FLOOR_MATERIAL_MODE in ("Metallic", "Mirror")
        and FLOOR_REFLECTION_STRENGTH > 0.001
    )
    fractal_surface_reflection_active = material_mode in ("Metallic", "Dielectric", "Glass", "Mirror")
    if object_mode == "Fractal" and (floor_reflection_active or fractal_surface_reflection_active):
        return "fractal_floor_reflect"
    # The Menger floor path uses its dedicated hierarchical-DDA reflection
    # tracer even when the object material itself is Standard. Its bounce count
    # is limited to one when MULTI_BOUNCE_ENABLED is disabled.
    if object_mode == "Menger Sponge" and (
        floor_reflection_active or material_mode in ("Metallic", "Dielectric", "Mirror")
    ):
        return "menger_reflect"
    family_variant = {
        "Fractal": "default", "4D Sphere": "scene_sphere", "4D Cube": "scene_cube",
        "Clifford Torus": "scene_torus", "Menger Sponge": "scene_menger",
        "Multi-Object Scene": "scene_multi",
    }.get(object_mode, "default")
    if not multi_bounce:
        return family_variant
    if object_mode == "Multi-Object Scene":
        scene_modes = []
        for obj in SCENE_OBJECTS:
            selected = obj.get("material", "Global")
            scene_modes.append(material_mode if selected == "Global" else selected)
        needs_glass = any(mode == "Glass" for mode in scene_modes)
        needs_reflection = any(mode in ("Metallic", "Dielectric", "Mirror") for mode in scene_modes)
        needs_floor_reflection = floor_reflection_active
        if needs_glass and (needs_reflection or needs_floor_reflection):
            return "multi_scene_optics"
        if needs_glass:
            return "multi_glass"
        if needs_reflection or needs_floor_reflection:
            return "multi_reflect"
        return "scene_multi"
    if object_mode == "Menger Sponge":
        if material_mode == "Glass":
            return "menger_glass"
        if material_mode in ("Metallic", "Dielectric", "Mirror"):
            return "menger_reflect"
    return family_variant


class ShaderCompileSplash:
    """Small Tk splash that shows which GLSL stage is compiling during startup."""
    def __init__(self):
        self.root = tk.Tk()
        self.root.title("Loading MandelJulia")
        self.root.geometry("440x128")
        self.root.resizable(False, False)
        self.message = tk.StringVar(value="Preparing renderer…")
        ttk.Label(self.root, text="MandelJulia — preparing renderer", font=("Arial", 12, "bold")).pack(padx=16, pady=(16, 5), anchor="w")
        ttk.Label(self.root, textvariable=self.message, wraplength=405).pack(padx=16, pady=3, anchor="w")
        self.bar = ttk.Progressbar(self.root, mode="indeterminate", maximum=100)
        self.bar.pack(fill="x", padx=16, pady=(4, 12))
        self.bar.start(12)
        self.root.update_idletasks()
        self.root.update()

    def update(self, message: str):
        try:
            self.message.set(message)
            self.root.update_idletasks()
            self.root.update()
        except tk.TclError:
            pass

    def close(self):
        try:
            self.bar.stop()
            self.root.destroy()
        except tk.TclError:
            pass


def _shader_cache_identity(variant: str, fragment_source: str, vertex_source: str | None = None) -> str:
    """Hash exact GLSL plus the active implementation identity for safe cache isolation."""
    def gl_string(enum):
        try:
            value = glGetString(enum)
            return value.decode("utf-8", "replace") if isinstance(value, bytes) else str(value or "")
        except Exception:
            return "unknown"
    identity = "\n".join((
        "MandelJulia-program-binary-v9-v361-de-hit-camera-reset", variant,
        gl_string(getattr(_gl, "GL_VENDOR", 0x1F00)),
        gl_string(getattr(_gl, "GL_RENDERER", 0x1F01)),
        gl_string(GL_VERSION), gl_string(getattr(_gl, "GL_SHADING_LANGUAGE_VERSION", 0x8B8C)),
        vertex_source if vertex_source is not None else VERTEX_SHADER, fragment_source,
    ))
    return hashlib.sha256(identity.encode("utf-8")).hexdigest()


def _program_binary_api_available() -> bool:
    if _gl is None:
        return False
    required = ("glGetProgramBinary", "glProgramBinary", "glProgramParameteri")
    if not all(callable(getattr(_gl, name, None)) for name in required):
        return False
    try:
        count = int(glGetIntegerv(getattr(_gl, "GL_NUM_PROGRAM_BINARY_FORMATS", 0x87FE)))
        return count > 0
    except Exception:
        return False


def _load_program_binary_cache(cache_key: str):
    """Return a linked cached program, or None for every cache/API failure."""
    if not PERSISTENT_SHADER_CACHE_ENABLED or not _program_binary_api_available():
        return None
    path = SHADER_CACHE_DIRECTORY / f"{cache_key}.bin"
    try:
        raw = path.read_bytes()
        if len(raw) < 12:
            raise ValueError("truncated cache record")
        magic, binary_format, binary_length = struct.unpack(">4sII", raw[:12])
        binary = raw[12:]
        if magic != b"MJGL" or binary_length != len(binary) or not binary:
            raise ValueError("invalid cache record")
        program = int(glCreateProgram())
        # The OpenGL/PyOpenGL entry point follows the C signature and requires
        # the byte count explicitly. Omitting it can make every cache load fail.
        _gl.glProgramBinary(program, int(binary_format), binary, int(binary_length))
        if not glGetProgramiv(program, GL_LINK_STATUS):
            glDeleteProgram(program)
            raise ValueError("driver rejected cached program binary")
        return program
    except Exception as error:
        print(f"Shader binary cache ignored ({path.name}): {type(error).__name__}: {error}", flush=True)
        try:
            path.unlink(missing_ok=True)
        except Exception:
            pass
        return None


def _gl_result_scalar_int(value, label: str) -> int:
    """Extract a genuine scalar from PyOpenGL/NumPy return values."""
    array = np.asarray(value)
    if array.size != 1:
        raise ValueError(
            f"{label} should contain one scalar, got shape={array.shape}, "
            f"size={array.size}, type={type(value).__name__}"
        )
    return int(array.reshape(-1)[0].item())


def _append_shader_build_metric(*, variant: str, family: str, cache_hit: bool,
                                source_chars: int, compile_seconds: float,
                                link_seconds: float, total_seconds: float,
                                success: bool, note: str = "") -> None:
    """Append one reproducible shader-build measurement without affecting rendering."""
    try:
        SHADER_BUILD_LOG_PATH.parent.mkdir(parents=True, exist_ok=True)
        new_file = not SHADER_BUILD_LOG_PATH.exists()
        with SHADER_BUILD_LOG_PATH.open("a", newline="", encoding="utf-8") as stream:
            writer = csv.writer(stream)
            if new_file:
                writer.writerow(("timestamp", "variant", "family", "cache_hit",
                                 "source_chars", "compile_seconds", "link_seconds",
                                 "total_seconds", "success", "note"))
            writer.writerow((datetime.now().isoformat(timespec="seconds"), variant, family,
                             int(cache_hit), int(source_chars), f"{compile_seconds:.6f}",
                             f"{link_seconds:.6f}", f"{total_seconds:.6f}",
                             int(success), note))
    except Exception as error:
        print(f"Shader build metric write skipped: {error}")


def _save_program_binary_cache(program: int, cache_key: str) -> bool:
    """Persist a driver binary using PyOpenGL's actual output ordering.

    The raw PyOpenGL glGetProgramBinary wrapper returns
    ``(binary, binaryFormat, length)``. The previous V3.5.0 code treated the
    format as the length, which on this Intel driver wrote only one byte.
    A C-signature-style wrapper may instead expose ``(length, format, binary)``.
    """
    if not PERSISTENT_SHADER_CACHE_ENABLED or not _program_binary_api_available():
        return False
    path = SHADER_CACHE_DIRECTORY / f"{cache_key}.bin"
    try:
        length_enum = getattr(_gl, "GL_PROGRAM_BINARY_LENGTH", 0x8741)
        requested_length = _gl_result_scalar_int(
            glGetProgramiv(program, length_enum), "GL_PROGRAM_BINARY_LENGTH")
        if requested_length <= 0:
            print("Shader binary cache skipped: driver reported no retrievable binary.", flush=True)
            return False

        result = _gl.glGetProgramBinary(program, requested_length)
        if not isinstance(result, (tuple, list)) or len(result) != 3:
            raise TypeError(
                "glGetProgramBinary expected a 3-item PyOpenGL result; "
                f"got type={type(result).__name__}, "
                f"len={len(result) if isinstance(result, (tuple, list)) else 'n/a'}")

        binary_index = None
        binary = None
        for index, item in enumerate(result):
            if isinstance(item, (bytes, bytearray, memoryview)):
                binary_index = index
                binary = bytes(item)
                break
            if isinstance(item, np.ndarray) and item.size > 1:
                binary_index = index
                # Preserve the exact byte representation for signed GLbyte
                # arrays; converting with .tobytes() keeps negative byte values.
                array = np.ascontiguousarray(item)
                if array.dtype.kind not in ("i", "u") or array.dtype.itemsize != 1:
                    raise TypeError(
                        f"Program binary array must contain 8-bit integers, got {array.dtype}")
                binary = array.tobytes()
                break

        if binary_index is None or not binary:
            raise ValueError(
                "glGetProgramBinary did not return a non-empty 8-bit byte buffer; "
                f"result types={[type(x).__name__ for x in result]}")

        scalars = [
            _gl_result_scalar_int(item, f"glGetProgramBinary result[{index}]")
            for index, item in enumerate(result) if index != binary_index
        ]
        if len(scalars) != 2:
            raise ValueError(f"Expected length and format scalars, got {scalars!r}")

        if binary_index == 0:
            # PyOpenGL raw wrapper: (binary, binaryFormat, length).
            binary_format, reported_length = scalars
        elif binary_index == 2:
            # Alternative C-order wrapper: (length, binaryFormat, binary).
            reported_length, binary_format = scalars
        else:
            # Unrecognized order: accept only an unambiguous length matching
            # the allocated buffer, otherwise fail rather than cache corruption.
            exact = [value for value in scalars if value == len(binary)]
            if len(exact) != 1:
                raise ValueError(
                    "Ambiguous glGetProgramBinary tuple order; refusing to cache "
                    f"binary_index={binary_index}, scalars={scalars}, buffer={len(binary)}")
            reported_length = exact[0]
            binary_format = next(value for value in scalars if value != reported_length)

        if reported_length <= 0 or reported_length > len(binary):
            raise ValueError(
                f"Driver binary length {reported_length} is inconsistent with "
                f"buffer size {len(binary)}")
        binary = binary[:reported_length]
        if len(binary) < 1024:
            raise ValueError(
                f"Refusing implausibly small {len(binary)}-byte program binary "
                f"(GL_PROGRAM_BINARY_LENGTH={requested_length})")

        SHADER_CACHE_DIRECTORY.mkdir(parents=True, exist_ok=True)
        payload = struct.pack(">4sII", b"MJGL", int(binary_format), len(binary)) + binary
        temporary = path.with_suffix(".tmp")
        temporary.write_bytes(payload)
        temporary.replace(path)
        print(
            f"Shader binary cache saved: {path.name} "
            f"({len(binary):,} bytes; format={int(binary_format)})", flush=True)
        return True
    except Exception as error:
        print(f"Shader binary cache write skipped: {type(error).__name__}: {error}", flush=True)
        return False


def _set_program_binary_retrievable(program: int):
    if _gl is None or not callable(getattr(_gl, "glProgramParameteri", None)):
        return
    try:
        _gl.glProgramParameteri(program, getattr(_gl, "GL_PROGRAM_BINARY_RETRIEVABLE_HINT", 0x8257), 1)
    except Exception:
        pass



def link_cached_fragment_program(label: str, fragment_source: str, *,
                                 vertex_source: str | None = None,
                                 force_relink: bool = False) -> int:
    """Compile/link any fullscreen pass with the same persistent binary cache.

    Cache keys include both stage sources, a program label, GL vendor/renderer,
    GL and GLSL versions. Thus all independent passes are cached separately.
    """
    vertex_source = VERTEX_SHADER if vertex_source is None else vertex_source
    cache_variant = f"pass:{label}"
    cache_key = _shader_cache_identity(cache_variant, fragment_source, vertex_source)
    started = time.perf_counter()
    if not force_relink:
        cached = _load_program_binary_cache(cache_key)
        if cached is not None:
            elapsed = time.perf_counter() - started
            print(f"Shader cache HIT: {label} ({elapsed:.3f}s)", flush=True)
            _append_shader_build_metric(variant=cache_variant, family="postprocess",
                cache_hit=True, source_chars=len(vertex_source) + len(fragment_source),
                compile_seconds=0.0, link_seconds=0.0, total_seconds=elapsed,
                success=True, note="pass binary cache hit")
            return cached
    shaders = []
    program = 0
    compile_elapsed = 0.0
    link_elapsed = 0.0
    try:
        for shader_type, source, stage_label in (
            (GL_VERTEX_SHADER, vertex_source, f"{label} vertex"),
            (GL_FRAGMENT_SHADER, fragment_source, f"{label} fragment"),
        ):
            t0 = time.perf_counter()
            shader = int(glCreateShader(shader_type))
            shaders.append(shader)
            glShaderSource(shader, source)
            glCompileShader(shader)
            if not glGetShaderiv(shader, GL_COMPILE_STATUS):
                raise RuntimeError(f"{stage_label} compilation failed: {glGetShaderInfoLog(shader)!r}")
            compile_elapsed += time.perf_counter() - t0
        program = int(glCreateProgram())
        _set_program_binary_retrievable(program)
        for shader in shaders:
            glAttachShader(program, shader)
        t0 = time.perf_counter()
        print(f"[GLSL] Starting link: {label} ({time.strftime('%H:%M:%S')})", flush=True)
        glLinkProgram(program)
        link_elapsed = time.perf_counter() - t0
        print(f"[GLSL] Link returned after {link_elapsed:.3f}s: {label}", flush=True)
        if not glGetProgramiv(program, GL_LINK_STATUS):
            raise RuntimeError(f"{label} link failed: {glGetProgramInfoLog(program)!r}")
        # Detach before releasing shader objects; the linked executable remains
        # valid, and driver/compiler source objects need not stay attached.
        for shader in shaders:
            try:
                glDetachShader(program, shader)
            except Exception:
                pass
            try:
                glDeleteShader(shader)
            except Exception:
                pass
        shaders.clear()
        saved = _save_program_binary_cache(program, cache_key)
        if not saved:
            print(f"[GLSL] WARNING: {label} binary was not cached.", flush=True)
        elapsed = time.perf_counter() - started
        _append_shader_build_metric(variant=cache_variant, family="postprocess",
            cache_hit=False, source_chars=len(vertex_source) + len(fragment_source),
            compile_seconds=compile_elapsed, link_seconds=link_elapsed,
            total_seconds=elapsed, success=True,
            note="forced pass relink" if force_relink else "pass cache miss")
        print(f"Shader build total: {label} {elapsed:.3f}s", flush=True)
        return program
    except Exception as error:
        elapsed = time.perf_counter() - started
        _append_shader_build_metric(variant=cache_variant, family="postprocess",
            cache_hit=False, source_chars=len(vertex_source) + len(fragment_source),
            compile_seconds=compile_elapsed, link_seconds=link_elapsed,
            total_seconds=elapsed, success=False, note=f"{type(error).__name__}: {error}")
        if program:
            glDeleteProgram(program)
        raise
    finally:
        for shader in shaders:
            try:
                glDeleteShader(shader)
            except Exception:
                pass


def create_shader_program(variant: str = "default", progress_callback=None, *,
                         force_relink: bool = False, save_cache: bool = True,
                         source_override: str | None = None,
                         metric_variant: str | None = None,
                         pass_kind: str = "forward"):
    """Build a compile-time-specialized scene program, optionally using cache."""
    fragment_source = source_override if source_override is not None else fragment_shader_for_variant(variant, pass_kind=pass_kind)
    metric_name = metric_variant or f"{variant}:{pass_kind}"
    cache_key = _shader_cache_identity(metric_name, fragment_source, VERTEX_SHADER)
    family = shader_family_for_variant(variant)
    started = time.perf_counter()
    source_chars = len(fragment_source)
    print(f"Shader source prepared: {variant} | pass={pass_kind} | family={family} | {source_chars:,} chars | {len(fragment_source.splitlines()):,} lines")
    dependency_report = _GLSL_DEPENDENCY_LAST_REPORT if source_override is None else {}
    if dependency_report and dependency_report.get("variant") == variant:
        print(f"GLSL dependency compiler: {dependency_report['functions_after']}/{dependency_report['functions_before']} functions retained | "
              f"{dependency_report['object_mode_branches_pruned']} mode branches pruned | "
              f"{dependency_report['removed_tail_statements']} unreachable tails removed")
    if not force_relink:
        cached = _load_program_binary_cache(cache_key)
        if cached is not None:
            elapsed = time.perf_counter() - started
            print(f"Shader cache HIT: {variant} ({elapsed:.3f}s)")
            _append_shader_build_metric(variant=metric_name, family=family, cache_hit=True,
                                        source_chars=source_chars, compile_seconds=0.0,
                                        link_seconds=0.0, total_seconds=elapsed,
                                        success=True, note="binary cache hit")
            if progress_callback is not None:
                progress_callback(f"Loaded {variant} from persistent GPU cache ({elapsed:.2f}s).")
            return cached
    shaders = []
    program = 0
    compile_elapsed = 0.0
    link_elapsed = 0.0
    def report(message):
        if progress_callback is not None:
            progress_callback(message)
    try:
        for shader_type, source, label in (
            (GL_VERTEX_SHADER, VERTEX_SHADER, "vertex shader"),
            (GL_FRAGMENT_SHADER, fragment_source, "fragment shader"),
        ):
            stage_started = time.perf_counter()
            report(f"Compiling {variant.replace('_', ' ')} — {label}…")
            shader = int(glCreateShader(shader_type))
            shaders.append(shader)
            glShaderSource(shader, source)
            glCompileShader(shader)
            if not glGetShaderiv(shader, GL_COMPILE_STATUS):
                log = glGetShaderInfoLog(shader)
                raise RuntimeError(f"{label} compilation failed: {log!r}")
            stage_elapsed = time.perf_counter() - stage_started
            compile_elapsed += stage_elapsed
            print(f"GLSL {variant} {label}: {stage_elapsed:.3f}s")
        report(f"Linking {variant.replace('_', ' ')} shader program…")
        program = int(glCreateProgram())
        _set_program_binary_retrievable(program)
        for shader in shaders:
            glAttachShader(program, shader)
        link_started = time.perf_counter()
        print(f"[GLSL] Starting link: {variant} ({time.strftime('%H:%M:%S')})", flush=True)
        glLinkProgram(program)
        link_elapsed = time.perf_counter() - link_started
        link_ok = bool(glGetProgramiv(program, GL_LINK_STATUS))
        print(f"[GLSL] Link returned after {link_elapsed:.2f} seconds.", flush=True)
        if not link_ok:
            log = glGetProgramInfoLog(program)
            raise RuntimeError(f"Shader link failed after {link_elapsed:.2f}s: {log!r}")
        print(f"[GLSL] Link successful: {variant}", flush=True)
        if save_cache:
            cache_saved = _save_program_binary_cache(program, cache_key)
            if not cache_saved:
                print("[GLSL] WARNING: Shader binary was not cached; next startup may relink.", flush=True)
        for shader in shaders:
            glDetachShader(program, shader)
            glDeleteShader(shader)
        shaders.clear()
        total_elapsed = time.perf_counter() - started
        _append_shader_build_metric(variant=metric_name, family=family, cache_hit=False,
                                    source_chars=source_chars, compile_seconds=compile_elapsed,
                                    link_seconds=link_elapsed, total_seconds=total_elapsed,
                                    success=True, note="forced cold link" if force_relink else "cache miss")
        report(f"{variant.replace('_', ' ')} shader loaded in {total_elapsed:.2f}s.")
        print(f"Shader build total: {variant} {total_elapsed:.3f}s")
        return program
    except Exception as error:
        total_elapsed = time.perf_counter() - started
        _append_shader_build_metric(variant=metric_name, family=family, cache_hit=False,
                                    source_chars=source_chars, compile_seconds=compile_elapsed,
                                    link_seconds=link_elapsed, total_seconds=total_elapsed,
                                    success=False, note=f"{type(error).__name__}: {error}")
        if program:
            glDeleteProgram(program)
        raise
    finally:
        for shader in shaders:
            try:
                glDeleteShader(shader)
            except Exception:
                pass


def benchmark_shader_variants(progress_callback=None, *, force_relink=True):
    """Cold-link every supported existing variant and write measurements to CSV.

    This is intentionally opt-in: on a pathological driver, one link may take
    many minutes. Each successful program is deleted immediately after measuring.
    """
    variants = (
        "default", "scene_sphere", "scene_cube", "scene_torus", "scene_menger",
        "scene_multi", "fractal_floor_reflect", "multi_reflect", "menger_reflect",
        "multi_glass", "menger_glass", "multi_scene_optics",
    )
    results = []
    for index, variant in enumerate(variants, 1):
        message = f"Shader benchmark {index}/{len(variants)}: {variant}"
        print(message, flush=True)
        if progress_callback is not None:
            progress_callback(message)
        before = time.perf_counter()
        program = create_shader_program(variant, progress_callback,
                                        force_relink=force_relink, save_cache=False)
        elapsed = time.perf_counter() - before
        glDeleteProgram(program)
        results.append((variant, elapsed))
    print("Shader variant benchmark complete:", results, flush=True)
    return results


def benchmark_shader_component_ablations(variant="default", components=None, progress_callback=None):
    """Cold-link a full family shader and one-function-group-at-a-time ablations.

    The link-time delta estimates how much each component group contributes to
    driver optimization. It is diagnostic rather than a proof of causality:
    removing a function can also change optimizer decisions elsewhere.
    """
    selected = tuple(components or (
        "fractal_orbit", "distance_estimation", "surface_normals", "shadows",
        "reflection", "glass_transmission",
    ))
    results = []
    builds = [("full", fragment_shader_for_variant(variant))]
    builds.extend((f"without_{name}", fragment_shader_for_variant(variant, (name,)))
                  for name in selected)
    for index, (label, source) in enumerate(builds, 1):
        metric_name = f"{variant}__{label}"
        message = f"Shader component benchmark {index}/{len(builds)}: {metric_name}"
        print(message, flush=True)
        if progress_callback is not None:
            progress_callback(message)
        started = time.perf_counter()
        program = create_shader_program(
            variant, progress_callback, force_relink=True, save_cache=False,
            source_override=source, metric_variant=metric_name,
        )
        elapsed = time.perf_counter() - started
        glDeleteProgram(program)
        results.append((label, len(source), elapsed))
    print("Shader component ablation results:", results, flush=True)
    return results


class CameraPostProcessPipeline:
    """Independent camera pass; the scene target alpha stores linear ray depth."""
    def __init__(self):
        # Pinhole rendering is the default. Do not compile or allocate the DOF
        # pipeline until the user actually enables depth of field.
        self.program = None
        self.framebuffer = 0
        self.texture = 0
        self.width = 0
        self.height = 0
        self.locations = {}
        self.initialized = False

    def _ensure_initialized(self):
        if self.initialized:
            return
        self._create_program()
        self.framebuffer = int(glGenFramebuffers(1))
        self.texture = int(glGenTextures(1))
        self.locations = {
            name: int(glGetUniformLocation(self.program, name))
            for name in ("uSceneTexture", "uResolution", "uDofPixelScale",
                         "uDepthOfFieldEnabled", "uFocusDistance", "uAutofocusEnabled",
                         "uFocusPoint", "uMaxFocusDistance",
                         "uApertureRadius", "uDofSamples", "uChromaticAberration")
        }
        self.initialized = True

    def _create_program(self):
        self.program = link_cached_fragment_program("camera_dof_chromatic", CAMERA_POST_FRAGMENT_SHADER)
        print("Camera DOF/chromatic post-process program loaded independently.", flush=True)

    def ensure_size(self, width, height):
        self._ensure_initialized()
        width, height = max(1, int(width)), max(1, int(height))
        if (width, height) == (self.width, self.height):
            return
        glBindTexture(GL_TEXTURE_2D, self.texture)
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, 0x2601)
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, 0x2601)
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE)
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE)
        glTexImage2D(GL_TEXTURE_2D, 0, 0x881A, width, height, 0, GL_RGBA, GL_FLOAT, None)
        glBindFramebuffer(GL_FRAMEBUFFER, self.framebuffer)
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, self.texture, 0)
        glDrawBuffer(GL_COLOR_ATTACHMENT0)
        if glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE:
            raise RuntimeError("Camera DOF framebuffer is incomplete; RGBA16F may be unsupported.")
        self.width, self.height = width, height
        glBindFramebuffer(GL_FRAMEBUFFER, 0)

    def begin_scene(self, width, height):
        self.ensure_size(width, height)
        glBindFramebuffer(GL_FRAMEBUFFER, self.framebuffer)
        glViewport(0, 0, self.width, self.height)
        glClear(GL_COLOR_BUFFER_BIT)

    def composite(self, vao, width, height, focus_distance, aperture_radius,
                  samples, enabled=True, target_framebuffer=0, pixel_scale=None,
                  autofocus=False, focus_point=(0.5, 0.5), max_focus_distance=8.0):
        self._ensure_initialized()
        glBindFramebuffer(GL_FRAMEBUFFER, int(target_framebuffer))
        glViewport(0, 0, int(width), int(height))
        glUseProgram(self.program)
        if _gl is not None and callable(getattr(_gl, "glActiveTexture", None)):
            _gl.glActiveTexture(0x84C0)
        glBindTexture(GL_TEXTURE_2D, self.texture)
        glUniform1i(self.locations["uSceneTexture"], 0)
        glUniform2f(self.locations["uResolution"], float(width), float(height))
        glUniform1f(self.locations["uDofPixelScale"],
                    float(pixel_scale if pixel_scale is not None else min(width, height)))
        glUniform1i(self.locations["uDepthOfFieldEnabled"], int(bool(enabled)))
        glUniform1f(self.locations["uFocusDistance"], float(focus_distance))
        glUniform1i(self.locations["uAutofocusEnabled"], int(bool(autofocus)))
        glUniform2f(self.locations["uFocusPoint"], float(focus_point[0]), float(focus_point[1]))
        glUniform1f(self.locations["uMaxFocusDistance"], float(max_focus_distance))
        glUniform1f(self.locations["uApertureRadius"], float(aperture_radius))
        glUniform1i(self.locations["uDofSamples"], int(samples))
        glUniform1f(self.locations["uChromaticAberration"], float(CAMERA_CHROMATIC_ABERRATION))
        glBindVertexArray(vao)
        glDrawArrays(GL_TRIANGLES, 0, 6)
        glBindVertexArray(0)
        glBindTexture(GL_TEXTURE_2D, 0)
        glUseProgram(0)

    def close(self):
        try:
            if self.texture:
                glDeleteTextures([self.texture])
                self.texture = 0
            if self.framebuffer:
                glDeleteFramebuffers(1, [self.framebuffer])
                self.framebuffer = 0
            if self.program:
                glDeleteProgram(self.program)
                self.program = None
        except Exception as error:
            print(f"Camera post-process cleanup warning: {error}")



# KHR/ARB_parallel_shader_compile use the same completion-status enum value.
GL_COMPLETION_STATUS_PARALLEL = 0x91B1


def supports_parallel_shader_compile() -> bool:
    """Return whether the driver can compile/link shaders without blocking the UI thread."""
    try:
        count = int(glGetIntegerv(GL_NUM_EXTENSIONS))
        extensions = set()
        for index in range(count):
            value = glGetStringi(GL_EXTENSIONS, index)
            if value:
                extensions.add(value.decode("ascii", "ignore") if isinstance(value, bytes) else str(value))
        return ("GL_KHR_parallel_shader_compile" in extensions
                or "GL_ARB_parallel_shader_compile" in extensions)
    except Exception:
        return False


def configure_parallel_shader_compiler():
    """Ask a supporting driver to use its available shader compiler workers."""
    if _gl is None:
        return False
    for function_name in ("glMaxShaderCompilerThreadsARB", "glMaxShaderCompilerThreadsKHR"):
        function = getattr(_gl, function_name, None)
        if callable(function):
            try:
                function(0xFFFFFFFF)  # implementation-selected maximum worker count
                print("Parallel shader compiler worker limit: driver maximum")
                return True
            except Exception as error:
                print(f"Could not set parallel shader worker hint: {error}")
    return False


def begin_parallel_shader_program(variant: str, pass_kind: str = "forward"):
    """Load a cached binary or submit compilation to the driver's worker threads."""
    fragment_source = fragment_shader_for_variant(variant, pass_kind=pass_kind)
    cache_key = _shader_cache_identity(f"{variant}:{pass_kind}", fragment_source, VERTEX_SHADER)
    cached = _load_program_binary_cache(cache_key)
    if cached is not None:
        print(f"Shader cache HIT: {variant}")
        return {"variant": variant, "pass_kind": pass_kind, "vertex": 0, "fragment": 0,
                "program": cached, "stage": "cached", "cache_key": cache_key,
                "started": time.perf_counter()}
    vertex = int(glCreateShader(GL_VERTEX_SHADER))
    fragment = int(glCreateShader(GL_FRAGMENT_SHADER))
    program = 0
    try:
        glShaderSource(vertex, VERTEX_SHADER)
        glCompileShader(vertex)
        glShaderSource(fragment, fragment_source)
        glCompileShader(fragment)
        return {"variant": variant, "pass_kind": pass_kind, "vertex": vertex, "fragment": fragment,
                "program": program, "stage": "compile", "cache_key": cache_key,
                "started": time.perf_counter()}
    except Exception:
        glDeleteShader(vertex)
        glDeleteShader(fragment)
        raise


def poll_parallel_shader_program(job):
    """Poll a parallel compile/link job; return program ID, None while pending, or raise."""
    vertex = job["vertex"]
    fragment = job["fragment"]
    if job["stage"] == "cached":
        return job["program"]
    if job["stage"] == "compile":
        if not (glGetShaderiv(vertex, GL_COMPLETION_STATUS_PARALLEL)
                and glGetShaderiv(fragment, GL_COMPLETION_STATUS_PARALLEL)):
            return None
        if not glGetShaderiv(vertex, GL_COMPILE_STATUS):
            log = glGetShaderInfoLog(vertex)
            raise RuntimeError("Vertex shader compilation failed: " + str(log))
        if not glGetShaderiv(fragment, GL_COMPILE_STATUS):
            log = glGetShaderInfoLog(fragment)
            raise RuntimeError("Fragment shader compilation failed: " + str(log))
        program = int(glCreateProgram())
        _set_program_binary_retrievable(program)
        glAttachShader(program, vertex)
        glAttachShader(program, fragment)
        glLinkProgram(program)
        job["program"] = program
        job["stage"] = "link"
        return None
    program = job["program"]
    status = ctypes.c_int(0)

    glGetProgramiv(
        program,
        GL_COMPLETION_STATUS_PARALLEL,
        ctypes.byref(status)
    )

    if not status.value:
        return None
    
    if not glGetProgramiv(program, GL_LINK_STATUS):
        log = glGetProgramInfoLog(program)
        glDeleteProgram(program)
        raise RuntimeError("Optical shader program link failed: " + str(log))
    _save_program_binary_cache(program, job.get("cache_key", ""))
    elapsed = time.perf_counter() - job.get("started", time.perf_counter())
    print(f"Shader build total: {job.get('variant', 'unknown')} {elapsed:.3f}s (parallel)")
    glDetachShader(program, vertex)
    glDetachShader(program, fragment)
    glDeleteShader(vertex)
    glDeleteShader(fragment)
    job["vertex"] = 0
    job["fragment"] = 0
    return program


def release_parallel_shader_job(job, delete_program: bool = True):
    """Release resources from a failed/cancelled parallel shader build."""
    for key in ("vertex", "fragment"):
        shader = int(job.get(key, 0) or 0)
        if shader:
            try:
                glDeleteShader(shader)
            except Exception:
                pass
            job[key] = 0
    program = int(job.get("program", 0) or 0)
    if delete_program and program:
        try:
            glDeleteProgram(program)
        except Exception:
            pass
        job["program"] = 0


def get_uniform_locations(program, names, *, strict: bool = True):
    """Cache uniform locations after linking; inactive-variant uniforms may be -1."""
    locations = {name: glGetUniformLocation(program, name) for name in names}
    missing = [name for name, location in locations.items() if location == -1]
    if missing and strict:
        raise RuntimeError("Missing or inactive shader uniforms: " + ", ".join(missing))
    # OpenGL specifies uniform uploads to location -1 as no-ops. Keeping the
    # complete key set means the existing shared upload/snapshot code stays simple.
    return locations


def upload_scene_object_uniforms(locations):
    """Upload the bounded scene object array to GLSL."""
    normalized = sanitize_scene_objects(SCENE_OBJECTS)
    positions = np.zeros((MAX_SCENE_OBJECTS, 4), dtype=np.float32)
    metadata = np.zeros((MAX_SCENE_OBJECTS, 4), dtype=np.float32)
    materials = np.zeros((MAX_SCENE_OBJECTS, 4), dtype=np.float32)
    tint_strength = np.zeros((MAX_SCENE_OBJECTS, 4), dtype=np.float32)
    for index, obj in enumerate(normalized):
        positions[index, :] = np.asarray(obj["position"], dtype=np.float32)
        metadata[index, :] = np.asarray((
            SCENE_OBJECT_TYPE_IDS[obj["type"]], obj["radius"], obj["radius2"], obj["thickness"]
        ), dtype=np.float32)
        materials[index, :] = np.asarray((
            SCENE_MATERIAL_MODE_IDS.get(obj.get("material", "Global"), -1),
            obj.get("roughness", MATERIAL_ROUGHNESS),
            obj.get("ior", MATERIAL_IOR),
            obj.get("transmission", MATERIAL_TRANSMISSION),
        ), dtype=np.float32)
        tint_strength[index, :] = np.asarray((
            *obj.get("color", CUSTOM_COLOR), obj.get("reflection_strength", METALLIC_REFLECTION_STRENGTH)
        ), dtype=np.float32)
    glUniform1i(locations["uSceneObjectCount"], len(normalized))
    glUniform4fv(locations["uSceneObjectPositions[0]"], MAX_SCENE_OBJECTS, np.ascontiguousarray(positions))
    glUniform4fv(locations["uSceneObjectMeta[0]"], MAX_SCENE_OBJECTS, np.ascontiguousarray(metadata))
    glUniform4fv(locations["uSceneObjectMaterial[0]"], MAX_SCENE_OBJECTS, np.ascontiguousarray(materials))
    glUniform4fv(locations["uSceneObjectTintStrength[0]"], MAX_SCENE_OBJECTS, np.ascontiguousarray(tint_strength))
    glUniform1f(locations["uSceneClipRadius"], compute_scene_clip_radius(normalized))


def set_fixed_uniforms(locations):
    """Upload uniforms that do not change during rendering."""
    for name, value in FIXED_UNIFORMS.items():
        location = locations[name]
        if name == "uShadingIterationLimit":
            glUniform1i(location, int(value))
        elif isinstance(value, int):
            glUniform1i(location, value)
        else:
            glUniform1f(location, float(value))
    upload_appearance_uniforms(locations)


def upload_appearance_uniforms(locations):
    """Upload color style, tint, and optional supersampling state."""
    glUniform1i(locations["uColorMode"], COLOR_MODE_IDS[COLOR_MODE])
    glUniform1i(locations["uComplexGraphColorMode"], COMPLEX_GRAPH_COLORING_MODE_IDS[COMPLEX_GRAPH_COLORING_MODE])
    glUniform1i(locations["uSceneAxisDisplay"], SCENE_AXIS_DISPLAY_IDS.get(SCENE_AXIS_DISPLAY, 0))
    glUniform1i(locations["uComplexGraphInputLines"], int(COMPLEX_GRAPH_INPUT_LINES))
    glUniform1f(locations["uComplexGraphLineDetail"], float(COMPLEX_GRAPH_LINE_DETAIL))
    glUniform1i(locations["uGhostOverlayEnabled"], int(GHOST_OVERLAY_ENABLED))
    glUniform1f(locations["uGhostOverlayStrength"], float(GHOST_OVERLAY_STRENGTH))
    glUniform1f(locations["uGhostOverlayAngle"], float(GHOST_OVERLAY_ANGLE))
    glUniform1i(locations["uGhostOverlayRayCount"], int(GHOST_OVERLAY_RAY_COUNT))
    glUniform1f(locations["uSurfaceGlow"], float(SURFACE_GLOW))
    glUniform1i(locations["uEscapeThresholdMode"], ESCAPE_THRESHOLD_MODE_IDS[ESCAPE_THRESHOLD_MODE])
    glUniform1i(locations["uFractalType"], FRACTAL_TYPE_IDS.get(FRACTAL_TYPE, 0))
    glUniform4fv(locations["uQuaternionZ0"], 1, np.asarray(QUATERNION_Z0, dtype=np.float32))
    glUniform4fv(locations["uQuaternionC"], 1, np.asarray(QUATERNION_C, dtype=np.float32))
    glUniform1i(locations["uPaletteStyle"], PALETTE_STYLE_IDS[PALETTE_STYLE])
    glUniform4fv(locations["uPalettePoint"], 1, np.asarray((PALETTE_POINT_X, PALETTE_POINT_Y, PALETTE_POINT_Z, PALETTE_POINT_W), dtype=np.float32))
    glUniform1i(locations["uGhostPaletteStyle"], GHOST_PALETTE_STYLE_IDS[GHOST_PALETTE_STYLE])
    glUniform1i(locations["uUserSphereEnabled"], int(USER_SPHERE_ENABLED))
    glUniform3f(locations["uUserSphereColor"], *USER_SPHERE_COLOR)
    glUniform1f(locations["uUserSphereRadius"], float(USER_SPHERE_RADIUS))
    glUniform1f(locations["uUserSphereDistance"], float(USER_SPHERE_DISTANCE))
    glUniform1i(locations["uDividerEnabled"], int(DIVIDER_ENABLED))
    glUniform4fv(locations["uDividerPoint"], 1, np.asarray(DIVIDER_POINT, dtype=np.float32))
    glUniform4fv(locations["uDividerNormal"], 1, np.asarray(DIVIDER_NORMAL, dtype=np.float32))
    glUniform1i(locations["uDividerKeepPositive"], int(DIVIDER_KEEP_POSITIVE))
    glUniform1i(locations["uProjectionMode"], PROJECTION_MODE_IDS[PROJECTION_MODE])
    glUniform1f(locations["uProjectionMorph"], float(PROJECTION_MORPH))
    upload_camera_shader_uniforms(locations)
    glUniform3f(locations["uMonoColor"], *CUSTOM_COLOR)
    glUniform1i(locations["uAntiAliasing"], int(ANTI_ALIASING))
    glUniform1i(locations["uMetallicEnabled"], int(METALLIC_ENABLED))
    glUniform1f(
        locations["uMetallicReflectionStrength"],
        float(METALLIC_REFLECTION_STRENGTH),
    )
    glUniform1f(locations["uMetallicGlossiness"], float(METALLIC_GLOSSINESS))
    glUniform1i(locations["uMaterialMode"], {"Standard": 0, "Metallic": 1, "Dielectric": 2, "Glass": 3, "Mirror": 4}[MATERIAL_MODE])
    glUniform1f(locations["uMaterialRoughness"], float(MATERIAL_ROUGHNESS))
    glUniform1f(locations["uMaterialIor"], float(MATERIAL_IOR))
    glUniform1f(locations["uMaterialTransmission"], float(MATERIAL_TRANSMISSION))
    glUniform1i(locations["uGlassPathSteps"], int(GLASS_PATH_STEPS))
    glUniform1i(locations["uGlassIterationCap"], int(GLASS_ITERATION_CAP))
    glUniform1i(locations["uMultiBounceEnabled"], int(MULTI_BOUNCE_ENABLED))
    glUniform1i(locations["uMaxOpticalBounces"], int(MAX_OPTICAL_BOUNCES))
    glUniform1i(locations["uSmoothEscapeColoring"], int(SMOOTH_ESCAPE_COLORING))
    glUniform1f(locations["uSmoothColorScale"], float(SMOOTH_COLOR_SCALE))
    glUniform1i(locations["uDistanceEstimationEnabled"], int(DISTANCE_ESTIMATION_ENABLED))
    glUniform1f(locations["uDistanceEstimationHitThreshold"], float(DISTANCE_ESTIMATION_HIT_THRESHOLD))
    glUniform2f(locations["uParameterOffset"], float(PARAMETER_OFFSET_X), float(PARAMETER_OFFSET_Y))
    glUniform1i(locations["uObjectMode"], OBJECT_MODE_IDS[OBJECT_MODE])
    glUniform1i(locations["uMengerIterations"], int(MENGER_ITERATIONS))
    glUniform1i(locations["uFloorEnabled"], int(FLOOR_ENABLED))
    glUniform1f(locations["uFloorHeight"], float(FLOOR_HEIGHT))
    glUniform3f(locations["uFloorColor"], *FLOOR_COLOR)
    glUniform1i(locations["uFloorMaterialMode"], FLOOR_MATERIAL_MODE_IDS.get(FLOOR_MATERIAL_MODE, 0))
    glUniform1f(locations["uFloorRoughness"], float(FLOOR_ROUGHNESS))
    glUniform1f(locations["uFloorReflectionStrength"], float(FLOOR_REFLECTION_STRENGTH))
    glUniform1i(locations["uFloorShadowsEnabled"], int(FLOOR_SHADOWS_ENABLED))
    # Start with normal stepping until the preview quality manager selects a mode.
    glUniform1f(locations["uPreviewStepScale"], 1.0)
    glUniform1f(locations["uPreviewLengthScale"], 1.0)
    upload_scene_object_uniforms(locations)
    glUniform1f(locations["uGeometryRadius"], float(GEOMETRY_RADIUS))
    glUniform1f(locations["uGeometryRadius2"], float(GEOMETRY_RADIUS_2))
    glUniform1f(locations["uGeometryThickness"], float(GEOMETRY_THICKNESS))
    glUniform1i(locations["uEnableShadows"], 1)
    glUniform1i(locations["uEnableNormalEstimation"], 1)


def upload_frame_uniforms(
    locations,
    camera,
    camera_rotation,
    light_position,
    width,
    height,
):
    """Upload uniforms that change between frames."""
    glUniform2f(
        locations["uResolution"],
        float(width),
        float(height),
    )
    glUniform2f(
        locations["uTileOrigin"],
        0.0,
        0.0,
    )
    if locations.get("uScreenshotFrameScale", -1) >= 0:
        glUniform1f(locations["uScreenshotFrameScale"], 1.0)
    if locations.get("uTemporalJitter", -1) >= 0:
        glUniform2f(locations["uTemporalJitter"], 0.0, 0.0)

    glUniform4fv(
        locations["uCameraPosition"],
        1,
        camera,
    )

    glUniformMatrix4fv(
        locations["uRotation"],
        1,
        GL_FALSE,
        np.ascontiguousarray(camera_rotation.T),
    )

    glUniform4fv(
        locations["uLightPosition"],
        1,
        light_position,
    )


def create_fullscreen_quad():
    """Create a VAO/VBO for two triangles covering the screen."""
    vertices = np.array(
        [
            -1.0, -1.0,
             1.0, -1.0,
             1.0,  1.0,

            -1.0, -1.0,
             1.0,  1.0,
            -1.0,  1.0,
        ],
        dtype=np.float32,
    )

    vao = glGenVertexArrays(1)
    vbo = glGenBuffers(1)

    glBindVertexArray(vao)
    glBindBuffer(GL_ARRAY_BUFFER, vbo)

    glBufferData(
        GL_ARRAY_BUFFER,
        vertices.nbytes,
        vertices,
        GL_STATIC_DRAW,
    )

    glEnableVertexAttribArray(0)

    glVertexAttribPointer(
        0,
        2,
        GL_FLOAT,
        GL_FALSE,
        0,
        None,
    )

    glBindBuffer(GL_ARRAY_BUFFER, 0)
    glBindVertexArray(0)

    return vao, vbo



TEMPORAL_ACCUMULATION_FRAGMENT_SHADER = r"""#version 330 core
out vec4 FragColor;
uniform vec2 uResolution;
uniform sampler2D uCurrentFrame;
uniform sampler2D uHistoryFrame;
uniform float uHistoryWeight;
uniform int uHistoryValid;
void main()
{
    vec2 uv = gl_FragCoord.xy / max(uResolution, vec2(1.0));
    vec4 current = texture(uCurrentFrame, uv);
    if (uHistoryValid == 0)
    {
        FragColor = current;
        return;
    }
    vec4 previous = texture(uHistoryFrame, uv);
    // Alpha stores linear primary-ray depth. Reject stale history at silhouettes
    // and depth discontinuities even when the global camera/settings signature
    // has not changed (e.g. stochastic geometry or a moving light source).
    float depthTolerance = max(0.008, 0.012 * max(current.a, 1.0));
    bool sameSurface = abs(previous.a - current.a) <= depthTolerance;
    vec3 result = sameSurface
        ? mix(previous.rgb, current.rgb, clamp(uHistoryWeight, 0.0, 1.0))
        : current.rgb;
    FragColor = vec4(result, current.a);
}
"""

class GBufferMultipassPipeline:
    """Primary-hit G-buffer, DE-aware fractal optics, and screen-space optics elsewhere."""
    def __init__(self):
        self.gbuffer_framebuffer = 0
        self.gbuffer_textures = []
        self.lighting_framebuffer = 0
        self.lighting_texture = 0
        self.shadow_framebuffer = 0
        self.shadow_texture = 0
        self.reflection_framebuffer = 0
        self.reflection_texture = 0
        self.refraction_framebuffer = 0
        self.refraction_texture = 0
        self.current_framebuffer = 0
        self.current_texture = 0
        self.history_framebuffers = []
        self.history_textures = []
        self.history_index = 0
        self.history_count = 0
        self.history_signature = None
        self.temporal_frame_index = 0
        self.width = 0
        self.height = 0
        self.enabled = True
        self.active_variant = None

        # Required compact stages are cached. Expensive/optional stages are lazy.
        self.lighting_program = self._link_program(GBUFFER_LIGHTING_FRAGMENT_SHADER, "gbuffer_deferred_lighting")
        self.composite_program = self._link_program(GBUFFER_FINAL_COMPOSITE_FRAGMENT_SHADER, "gbuffer_final_composite")
        self.temporal_program = None
        self.shadow_program = None
        self.shadow_variant = None
        self.reflection_program = None
        self.refraction_program = None
        self.reflection_programs = {}
        self.reflection_locations_by_kind = {}
        self.reflection_program_kind = None
        self.lighting_locations = self._uniforms(self.lighting_program, (
            "uGAlbedoDepth", "uGPosition", "uGNormal", "uGMaterial", "uGAux",
            "uShadowTexture", "uCameraPosition", "uLightPosition", "uResolution", "uSurfaceGlow", "uSceneAxisDisplay",
        ))
        self.composite_locations = self._uniforms(self.composite_program, (
            "uGAlbedoDepth", "uGPosition", "uGNormal", "uGMaterial", "uGAux", "uLightingTexture",
            "uReflectionTexture", "uRefractionTexture", "uCameraPosition", "uResolution",
            "uReflectionEnabled", "uRefractionEnabled", "uExposureEV",
            "uCameraContrast", "uCameraSaturation", "uLensVignette", "uToneMapping",
        ))
        self.temporal_locations = {}
        self.shadow_locations = {}
        self.reflection_locations = {}
        self.refraction_locations = {}
        self.gbuffer_framebuffer = self._gen_one(glGenFramebuffers(1))
        self.lighting_framebuffer = self._gen_one(glGenFramebuffers(1))
        print("G-buffer renderer: primary -> DE-aware shadow -> deferred lighting -> DE/screen-space reflection and refraction -> composite.", flush=True)

    @staticmethod
    def _gen_one(value):
        arr = np.asarray(value).reshape(-1)
        if arr.size < 1:
            raise RuntimeError("OpenGL did not return a framebuffer/texture/program identifier.")
        return int(arr[0])

    @staticmethod
    def _uniforms(program, names):
        return {name: int(glGetUniformLocation(program, name)) for name in names}

    @staticmethod
    def _link_program(fragment_source, label):
        return link_cached_fragment_program(label, fragment_source)

    def _ensure_temporal_program(self):
        if self.temporal_program is None:
            self.temporal_program = self._link_program(
                TEMPORAL_ACCUMULATION_FRAGMENT_SHADER, "temporal_accumulation"
            )
            self.temporal_locations = self._uniforms(self.temporal_program, (
                "uResolution", "uCurrentFrame", "uHistoryFrame", "uHistoryWeight", "uHistoryValid",
            ))
        return self.temporal_program

    def _ensure_shadow_program(self, variant, scene_locations):
        if self.shadow_program is not None and self.shadow_variant == variant:
            return self.shadow_program
        if self.shadow_program:
            glDeleteProgram(self.shadow_program)
        source = shadow_pass_fragment_shader(variant)
        self.shadow_program = self._link_program(source, f"shadow_{variant}")
        self.shadow_variant = variant
        names = set(scene_locations) | {"uShadowPosition", "uShadowNormal", "uShadowMaterial", "uResolution"}
        self.shadow_locations = self._uniforms(self.shadow_program, sorted(names))
        return self.shadow_program

    def _ensure_optical_programs(self, need_reflection, need_refraction,
                                 scene_locations=None, use_fractal_de_reflection=False):
        if need_reflection:
            reflection_kind = ("fractal_de_floor" if FLOOR_ENABLED else "fractal_de_surface") if use_fractal_de_reflection else "screen_space"
            if reflection_kind not in self.reflection_programs:
                if reflection_kind.startswith("fractal_de_"):
                    include_floor = reflection_kind == "fractal_de_floor"
                    reflection_source = fractal_de_reflection_fragment_shader(include_floor=include_floor)
                    reflection_label = f"gbuffer_{reflection_kind}_reflection"
                    program = self._link_program(reflection_source, reflection_label)
                    scene_names = tuple((scene_locations or {}).keys())
                    sampler_names = (
                        "uGAlbedoDepth", "uGPosition", "uGNormal", "uGMaterial", "uGAux",
                    )
                    locations = self._uniforms(program, scene_names + sampler_names)
                else:
                    program = self._link_program(
                        GBUFFER_REFLECTION_FRAGMENT_SHADER, "gbuffer_reflection"
                    )
                    locations = self._uniforms(program, (
                        "uGAlbedoDepth", "uGPosition", "uGNormal", "uGMaterial", "uGAux",
                        "uLightingTexture", "uCameraPosition", "uRotation", "uResolution",
                        "uFullResolution", "uTileOrigin", "uScreenshotFrameScale", "uFov", "uCameraZoom", "uMaxDistance", "uProjectionMode",
                        "uMultiBounceEnabled", "uMaxOpticalBounces",
                    ))
                self.reflection_programs[reflection_kind] = program
                self.reflection_locations_by_kind[reflection_kind] = locations
            self.reflection_program_kind = reflection_kind
            self.reflection_program = self.reflection_programs[reflection_kind]
            self.reflection_locations = self.reflection_locations_by_kind[reflection_kind]
        if need_refraction and self.refraction_program is None:
            self.refraction_program = self._link_program(
                GBUFFER_REFRACTION_FRAGMENT_SHADER, "gbuffer_refraction"
            )
            self.refraction_locations = self._uniforms(self.refraction_program, (
                "uGAlbedoDepth", "uGPosition", "uGNormal", "uGMaterial", "uGAux",
                "uLightingTexture", "uCameraPosition", "uRotation", "uResolution",
                "uFullResolution", "uTileOrigin", "uScreenshotFrameScale", "uFov", "uCameraZoom", "uMaxDistance", "uProjectionMode",
                "uMultiBounceEnabled", "uMaxOpticalBounces",
            ))

    @staticmethod
    def _bind_single_texture(unit, texture):
        if _gl is not None and callable(getattr(_gl, "glActiveTexture", None)):
            _gl.glActiveTexture(0x84C0 + int(unit))
        glBindTexture(GL_TEXTURE_2D, int(texture))

    def _active_optical_paths(self):
        modes = [MATERIAL_MODE]
        for item in SCENE_OBJECTS if isinstance(SCENE_OBJECTS, (list, tuple)) else ():
            selected = item.get("material", "Global") if isinstance(item, dict) else "Global"
            modes.append(MATERIAL_MODE if selected in (None, "Global") else selected)
        reflection = any(mode in ("Metallic", "Dielectric", "Mirror", "Glass") for mode in modes)
        reflection = reflection or (METALLIC_ENABLED and METALLIC_REFLECTION_STRENGTH > 0.001)
        floor_reflection = (FLOOR_ENABLED and FLOOR_MATERIAL_MODE in ("Metallic", "Mirror")
                            and FLOOR_REFLECTION_STRENGTH > 0.001)
        refraction = any(mode == "Glass" for mode in modes)
        return bool(reflection or floor_reflection or refraction), bool(refraction)

    def _bind_optical_inputs(self, program, locations, camera, rotation, width, height,
                             full_resolution=None, tile_origin=(0.0, 0.0),
                             ray_frame_scale=1.0):
        self._bind_gbuffer_textures()
        for name, unit in (("uGAlbedoDepth", 0), ("uGPosition", 1), ("uGNormal", 2),
                           ("uGMaterial", 3), ("uGAux", 4)):
            glUniform1i(locations[name], unit)
        self._bind_single_texture(5, self.lighting_texture)
        glUniform1i(locations["uLightingTexture"], 5)
        glUniform4fv(locations["uCameraPosition"], 1, np.asarray(camera, dtype=np.float32))
        glUniformMatrix4fv(locations["uRotation"], 1, GL_FALSE,
                           np.ascontiguousarray(np.asarray(rotation, dtype=np.float32).T))
        glUniform2f(locations["uResolution"], float(width), float(height))
        full_w, full_h = full_resolution if full_resolution is not None else (width, height)
        glUniform2f(locations["uFullResolution"], float(full_w), float(full_h))
        glUniform2f(locations["uTileOrigin"], float(tile_origin[0]), float(tile_origin[1]))
        if locations.get("uScreenshotFrameScale", -1) >= 0:
            glUniform1f(locations["uScreenshotFrameScale"], float(ray_frame_scale))
        glUniform1f(locations["uFov"], float(FOV))
        glUniform1f(locations["uCameraZoom"], float(CAMERA_ZOOM))
        glUniform1i(locations["uProjectionMode"], int(PROJECTION_MODE_IDS.get(PROJECTION_MODE, 0)))
        glUniform1f(locations["uMaxDistance"], float(MAX_DISTANCE))
        if locations.get("uMultiBounceEnabled", -1) >= 0:
            glUniform1i(locations["uMultiBounceEnabled"], int(MULTI_BOUNCE_ENABLED))
        if locations.get("uMaxOpticalBounces", -1) >= 0:
            glUniform1i(locations["uMaxOpticalBounces"], int(MAX_OPTICAL_BOUNCES))

    def _new_rgba16f_texture(self, width, height):
        texture = self._gen_one(glGenTextures(1))
        glBindTexture(GL_TEXTURE_2D, texture)
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST)
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST)
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE)
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE)
        glTexImage2D(GL_TEXTURE_2D, 0, GBUFFER_FORMAT_RGBA16F, width, height, 0, GL_RGBA, GL_FLOAT, None)
        return texture

    def ensure_size(self, width, height):
        width, height = max(1, int(width)), max(1, int(height))
        if (width, height) == (self.width, self.height):
            return
        self._delete_targets()
        self.width, self.height = width, height
        self.gbuffer_textures = []
        for _ in range(GBUFFER_ATTACHMENT_COUNT):
            self.gbuffer_textures.append(self._new_rgba16f_texture(width, height))
        glBindFramebuffer(GL_FRAMEBUFFER, self.gbuffer_framebuffer)
        attachments = []
        for index, texture in enumerate(self.gbuffer_textures):
            attachment = 0x8CE0 + index  # GL_COLOR_ATTACHMENT0 + index
            attachments.append(attachment)
            glFramebufferTexture2D(GL_FRAMEBUFFER, attachment, GL_TEXTURE_2D, texture, 0)
        glDrawBuffers(len(attachments), attachments)
        if glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE:
            raise RuntimeError("G-buffer framebuffer is incomplete; five RGBA16F render targets are required.")

        self.lighting_texture = self._new_rgba16f_texture(width, height)
        glBindFramebuffer(GL_FRAMEBUFFER, self.lighting_framebuffer)
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, self.lighting_texture, 0)
        glDrawBuffer(GL_COLOR_ATTACHMENT0)
        if glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE:
            raise RuntimeError("Deferred-lighting framebuffer is incomplete.")

        # Independent visibility and optical outputs. These targets are shared
        # across their passes and are resized only when the viewport changes.
        self.shadow_texture = self._new_rgba16f_texture(width, height)
        self.shadow_framebuffer = self._gen_one(glGenFramebuffers(1))
        glBindFramebuffer(GL_FRAMEBUFFER, self.shadow_framebuffer)
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, self.shadow_texture, 0)
        glDrawBuffer(GL_COLOR_ATTACHMENT0)
        if glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE:
            raise RuntimeError("Shadow visibility framebuffer is incomplete.")

        self.reflection_texture = self._new_rgba16f_texture(width, height)
        self.reflection_framebuffer = self._gen_one(glGenFramebuffers(1))
        glBindFramebuffer(GL_FRAMEBUFFER, self.reflection_framebuffer)
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, self.reflection_texture, 0)
        glDrawBuffer(GL_COLOR_ATTACHMENT0)
        if glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE:
            raise RuntimeError("Reflection framebuffer is incomplete.")

        self.refraction_texture = self._new_rgba16f_texture(width, height)
        self.refraction_framebuffer = self._gen_one(glGenFramebuffers(1))
        glBindFramebuffer(GL_FRAMEBUFFER, self.refraction_framebuffer)
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, self.refraction_texture, 0)
        glDrawBuffer(GL_COLOR_ATTACHMENT0)
        if glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE:
            raise RuntimeError("Refraction framebuffer is incomplete.")

        self.current_framebuffer = self._gen_one(glGenFramebuffers(1))
        self.current_texture = self._new_rgba16f_texture(width, height)
        glBindFramebuffer(GL_FRAMEBUFFER, self.current_framebuffer)
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, self.current_texture, 0)
        glDrawBuffer(GL_COLOR_ATTACHMENT0)
        if glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE:
            raise RuntimeError("Temporal current-frame framebuffer is incomplete.")

        self.history_framebuffers = []
        self.history_textures = []
        for _ in range(2):
            history_fbo = self._gen_one(glGenFramebuffers(1))
            history_texture = self._new_rgba16f_texture(width, height)
            glBindFramebuffer(GL_FRAMEBUFFER, history_fbo)
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, history_texture, 0)
            glDrawBuffer(GL_COLOR_ATTACHMENT0)
            if glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE:
                raise RuntimeError("Temporal history framebuffer is incomplete.")
            self.history_framebuffers.append(history_fbo)
            self.history_textures.append(history_texture)
        self.history_index = 0
        self.history_count = 0
        self.history_signature = None
        self.temporal_frame_index = 0
        glBindFramebuffer(GL_FRAMEBUFFER, 0)
        glBindTexture(GL_TEXTURE_2D, 0)

    def _bind_gbuffer_textures(self):
        if _gl is None or not callable(getattr(_gl, "glActiveTexture", None)):
            raise RuntimeError("OpenGL active texture entry point is unavailable.")
        for unit, texture in enumerate(self.gbuffer_textures):
            _gl.glActiveTexture(0x84C0 + unit)  # GL_TEXTURE0 + unit
            glBindTexture(GL_TEXTURE_2D, texture)

    def render(self, scene_program, vao, scene_locations, camera, rotation, light,
               width, height, *, camera_postprocess=None, use_dof=False,
               target_framebuffer=0, full_resolution=None, tile_origin=(0.0, 0.0),
               pixel_scale=None, temporal_aa=False, temporal_signature=None,
               variant="default", autofocus=False, defer_camera_effects=False,
               ray_frame_scale=1.0):
        self.ensure_size(width, height)
        self.active_variant = variant
        temporal_active = bool(temporal_aa and TEMPORAL_AA_ENABLED)
        if temporal_active:
            self._ensure_temporal_program()
            if temporal_signature != self.history_signature:
                self.history_signature = temporal_signature
                self.history_count = 0
                self.history_index = 0
            jitter_index = self.temporal_frame_index + 1
            jitter = (self._halton(jitter_index, 2) - 0.5,
                      self._halton(jitter_index, 3) - 0.5)
            self.temporal_frame_index += 1
        else:
            jitter = (0.0, 0.0)
            self.history_count = 0
            self.history_signature = None

        jitter_location = scene_locations.get("uTemporalJitter", -1)
        glUseProgram(scene_program)
        if jitter_location >= 0:
            glUniform2f(jitter_location, float(jitter[0]), float(jitter[1]))

        # Pass 1: compile-time-specialized primary-only scene traversal. It has
        # no forward-render branch and no shadowVisibility() dependency.
        glBindFramebuffer(GL_FRAMEBUFFER, self.gbuffer_framebuffer)
        glViewport(0, 0, self.width, self.height)
        glClear(GL_COLOR_BUFFER_BIT)
        glUseProgram(scene_program)
        glBindVertexArray(vao)
        glDrawArrays(GL_TRIANGLES, 0, 6)

        # Pass 1b: evaluate shadows against the finished primary-hit G-buffer.
        # This is the only scene program in the normal path that contains the
        # expensive shadow-ray routines. Disabling the pass yields fully lit
        # visibility without ever compiling the shadow program.
        glBindFramebuffer(GL_FRAMEBUFFER, self.shadow_framebuffer)
        glDrawBuffer(GL_COLOR_ATTACHMENT0)
        glViewport(0, 0, self.width, self.height)
        if SEPARATE_SHADOW_PASS_ENABLED:
            shadow_program = self._ensure_shadow_program(variant, scene_locations)
            glClear(GL_COLOR_BUFFER_BIT)
            glUseProgram(shadow_program)
            # These are the same scene settings, but uniforms are program-local.
            set_fixed_uniforms(self.shadow_locations)
            upload_frame_uniforms(self.shadow_locations, camera, rotation, light, width, height)
            self._bind_single_texture(0, self.gbuffer_textures[1])
            self._bind_single_texture(1, self.gbuffer_textures[2])
            self._bind_single_texture(2, self.gbuffer_textures[3])
            glUniform1i(self.shadow_locations["uShadowPosition"], 0)
            glUniform1i(self.shadow_locations["uShadowNormal"], 1)
            glUniform1i(self.shadow_locations["uShadowMaterial"], 2)
            glBindVertexArray(vao)
            glDrawArrays(GL_TRIANGLES, 0, 6)
        else:
            clear_buffer = getattr(_gl, "glClearBufferfv", None) if _gl is not None else None
            if callable(clear_buffer):
                clear_buffer(getattr(_gl, "GL_COLOR", 0x1800), 0,
                             np.asarray((1.0, 1.0, 1.0, 1.0), dtype=np.float32))
            else:
                # OpenGL 3.3 supports glClearBufferfv; retain a guarded fallback
                # for unusual PyOpenGL wrappers that fail to expose that symbol.
                get_clear = getattr(_gl, "glGetFloatv", None) if _gl is not None else None
                set_clear = getattr(_gl, "glClearColor", None) if _gl is not None else None
                if not (callable(get_clear) and callable(set_clear)):
                    raise RuntimeError("Cannot clear the disabled shadow target to full visibility.")
                old_clear = np.asarray(get_clear(getattr(_gl, "GL_COLOR_CLEAR_VALUE", 0x0C22))).reshape(-1)
                set_clear(1.0, 1.0, 1.0, 1.0)
                glClear(GL_COLOR_BUFFER_BIT)
                set_clear(*[float(x) for x in old_clear[:4]])

        # Pass 2: deferred direct lighting combines material attributes with the
        # independently computed shadow visibility.
        glBindFramebuffer(GL_FRAMEBUFFER, self.lighting_framebuffer)
        glDrawBuffer(GL_COLOR_ATTACHMENT0)
        glViewport(0, 0, self.width, self.height)
        glClear(GL_COLOR_BUFFER_BIT)
        self._bind_gbuffer_textures()
        self._bind_single_texture(5, self.shadow_texture)
        glUseProgram(self.lighting_program)
        for name, unit in (("uGAlbedoDepth", 0), ("uGPosition", 1), ("uGNormal", 2),
                           ("uGMaterial", 3), ("uGAux", 4), ("uShadowTexture", 5)):
            glUniform1i(self.lighting_locations[name], unit)
        glUniform4fv(self.lighting_locations["uCameraPosition"], 1, np.asarray(camera, dtype=np.float32))
        glUniform4fv(self.lighting_locations["uLightPosition"], 1, np.asarray(light, dtype=np.float32))
        glUniform2f(self.lighting_locations["uResolution"], float(width), float(height))
        glUniform1f(self.lighting_locations["uSurfaceGlow"], float(SURFACE_GLOW))
        glUniform1i(self.lighting_locations["uSceneAxisDisplay"], SCENE_AXIS_DISPLAY_IDS.get(SCENE_AXIS_DISPLAY, 0))
        glBindVertexArray(vao)
        glDrawArrays(GL_TRIANGLES, 0, 6)

        # Determine which independent optical programs are actually needed.
        needs_reflection, needs_refraction = self._active_optical_paths()
        use_fractal_de_reflection = bool(
            OBJECT_MODE == "Fractal" and DISTANCE_ESTIMATION_ENABLED
        )
        self._ensure_optical_programs(
            needs_reflection, needs_refraction,
            scene_locations=scene_locations,
            use_fractal_de_reflection=use_fractal_de_reflection,
        )
        full_w, full_h = full_resolution if full_resolution is not None else (width, height)
        if needs_reflection:
            glBindFramebuffer(GL_FRAMEBUFFER, self.reflection_framebuffer)
            glDrawBuffer(GL_COLOR_ATTACHMENT0)
            glViewport(0, 0, self.width, self.height)
            glClear(GL_COLOR_BUFFER_BIT)
            glUseProgram(self.reflection_program)
            if self.reflection_program_kind.startswith("fractal_de_"):
                # This compact shader reuses the same scene uniforms and
                # distance-estimator code as the forward tracer, but only traces
                # secondary rays from the already populated primary G-buffer.
                set_fixed_uniforms(self.reflection_locations)
                upload_frame_uniforms(self.reflection_locations, camera, rotation, light, width, height)
                self._bind_gbuffer_textures()
                for name, unit in (("uGAlbedoDepth", 0), ("uGPosition", 1),
                                   ("uGNormal", 2), ("uGMaterial", 3), ("uGAux", 4)):
                    glUniform1i(self.reflection_locations[name], unit)
            else:
                self._bind_optical_inputs(self.reflection_program, self.reflection_locations,
                                          camera, rotation, width, height,
                                          full_resolution=(full_w, full_h), tile_origin=tile_origin,
                                          ray_frame_scale=ray_frame_scale)
            glBindVertexArray(vao)
            glDrawArrays(GL_TRIANGLES, 0, 6)
        if needs_refraction:
            glBindFramebuffer(GL_FRAMEBUFFER, self.refraction_framebuffer)
            glDrawBuffer(GL_COLOR_ATTACHMENT0)
            glViewport(0, 0, self.width, self.height)
            glClear(GL_COLOR_BUFFER_BIT)
            glUseProgram(self.refraction_program)
            self._bind_optical_inputs(self.refraction_program, self.refraction_locations,
                                      camera, rotation, width, height,
                                      full_resolution=(full_w, full_h), tile_origin=tile_origin,
                                      ray_frame_scale=ray_frame_scale)
            glBindVertexArray(vao)
            glDrawArrays(GL_TRIANGLES, 0, 6)

        requested_target = int(target_framebuffer)
        final_scene_target = self.current_framebuffer if temporal_active else requested_target
        needs_camera_composite = bool(
            not defer_camera_effects
            and camera_postprocess is not None
            and (use_dof or CAMERA_CHROMATIC_ABERRATION > 1e-6)
        )
        if needs_camera_composite:
            camera_postprocess.begin_scene(width, height)
            optical_target = camera_postprocess.framebuffer
        else:
            optical_target = final_scene_target
            glBindFramebuffer(GL_FRAMEBUFFER, optical_target)
            if optical_target:
                glDrawBuffer(GL_COLOR_ATTACHMENT0)
            glViewport(0, 0, self.width, self.height)
        # Final compact composite: mixes independently produced optical paths
        # and performs exposure/tone/vignette. No secondary-ray routines here.
        glUseProgram(self.composite_program)
        self._bind_single_texture(0, self.gbuffer_textures[0])
        self._bind_single_texture(1, self.gbuffer_textures[1])
        self._bind_single_texture(2, self.gbuffer_textures[2])
        self._bind_single_texture(3, self.gbuffer_textures[3])
        self._bind_single_texture(4, self.gbuffer_textures[4])
        self._bind_single_texture(5, self.lighting_texture)
        self._bind_single_texture(6, self.reflection_texture if needs_reflection else self.lighting_texture)
        self._bind_single_texture(7, self.refraction_texture if needs_refraction else self.lighting_texture)
        for name, unit in (("uGAlbedoDepth", 0), ("uGPosition", 1), ("uGNormal", 2),
                           ("uGMaterial", 3), ("uGAux", 4), ("uLightingTexture", 5),
                           ("uReflectionTexture", 6),
                           ("uRefractionTexture", 7)):
            glUniform1i(self.composite_locations[name], unit)
        glUniform2f(self.composite_locations["uResolution"], float(width), float(height))
        glUniform4fv(self.composite_locations["uCameraPosition"], 1, np.asarray(camera, dtype=np.float32))
        glUniform1i(self.composite_locations["uReflectionEnabled"], int(needs_reflection))
        glUniform1i(self.composite_locations["uRefractionEnabled"], int(needs_refraction))
        if defer_camera_effects:
            glUniform1f(self.composite_locations["uExposureEV"], 0.0)
            glUniform1f(self.composite_locations["uCameraContrast"], 1.0)
            glUniform1f(self.composite_locations["uCameraSaturation"], 1.0)
            glUniform1f(self.composite_locations["uLensVignette"], 0.0)
            glUniform1i(self.composite_locations["uToneMapping"], 0)
        else:
            glUniform1f(self.composite_locations["uExposureEV"], float(CAMERA_EXPOSURE_EV))
            glUniform1f(self.composite_locations["uCameraContrast"], float(CAMERA_CONTRAST))
            glUniform1f(self.composite_locations["uCameraSaturation"], float(CAMERA_SATURATION))
            glUniform1f(self.composite_locations["uLensVignette"], float(CAMERA_VIGNETTE))
            glUniform1i(self.composite_locations["uToneMapping"], int(CAMERA_TONE_MAPPING_IDS.get(CAMERA_TONE_MAPPING, 0)))
        glBindVertexArray(vao)
        glDrawArrays(GL_TRIANGLES, 0, 6)

        if needs_camera_composite:
            camera_postprocess.composite(
                vao, width, height, CAMERA_FOCUS_DISTANCE, CAMERA_APERTURE_RADIUS,
                CAMERA_DOF_SAMPLES, enabled=use_dof, target_framebuffer=final_scene_target,
                pixel_scale=pixel_scale if pixel_scale is not None else min(width, height),
                autofocus=bool(autofocus), focus_point=CAMERA_FOCUS_POINT,
                max_focus_distance=MAX_DISTANCE,
            )
        if temporal_active:
            self._accumulate_temporal(vao, requested_target)
        glBindTexture(GL_TEXTURE_2D, 0)
        glUseProgram(0)
        glBindVertexArray(0)
        glBindFramebuffer(GL_FRAMEBUFFER, 0)

    @staticmethod
    def _halton(index, base):
        value = 0.0
        fraction = 1.0 / float(base)
        i = int(index)
        while i > 0:
            value += fraction * float(i % base)
            i //= base
            fraction /= float(base)
        return value

    def _accumulate_temporal(self, vao, target_framebuffer):
        read_index = self.history_index
        write_index = 1 - read_index
        history_valid = self.history_count > 0
        history_weight = 1.0 / float(min(self.history_count, max(1, TEMPORAL_AA_MAX_HISTORY - 1)) + 1)
        glBindFramebuffer(GL_FRAMEBUFFER, self.history_framebuffers[write_index])
        glDrawBuffer(GL_COLOR_ATTACHMENT0)
        glViewport(0, 0, self.width, self.height)
        glUseProgram(self.temporal_program)
        _gl.glActiveTexture(0x84C0)  # GL_TEXTURE0
        glBindTexture(GL_TEXTURE_2D, self.current_texture)
        _gl.glActiveTexture(0x84C1)  # GL_TEXTURE1
        glBindTexture(GL_TEXTURE_2D, self.history_textures[read_index])
        glUniform2f(self.temporal_locations["uResolution"], float(self.width), float(self.height))
        glUniform1i(self.temporal_locations["uCurrentFrame"], 0)
        glUniform1i(self.temporal_locations["uHistoryFrame"], 1)
        glUniform1f(self.temporal_locations["uHistoryWeight"], history_weight)
        glUniform1i(self.temporal_locations["uHistoryValid"], int(history_valid))
        glBindVertexArray(vao)
        glDrawArrays(GL_TRIANGLES, 0, 6)

        # Present the accumulated history without another shader program.
        glBindFramebuffer(0x8CA8, self.history_framebuffers[write_index])  # READ_FRAMEBUFFER
        glBindFramebuffer(0x8CA9, int(target_framebuffer))                # DRAW_FRAMEBUFFER
        blit_framebuffer = getattr(_gl, "glBlitFramebuffer", None) if _gl is not None else None
        if not callable(blit_framebuffer):
            raise RuntimeError("OpenGL framebuffer blitting is unavailable; temporal accumulation cannot be presented.")
        blit_framebuffer(0, 0, self.width, self.height,
                         0, 0, self.width, self.height,
                         GL_COLOR_BUFFER_BIT, GL_NEAREST)
        glBindFramebuffer(GL_FRAMEBUFFER, 0)
        self.history_index = write_index
        self.history_count = min(self.history_count + 1, max(1, TEMPORAL_AA_MAX_HISTORY))

    def read_focus_distance(self, focus_point=(0.5, 0.5)):
        """Read the selected G-buffer surface depth for autofocus/manual-focus synchronization."""
        if not self.gbuffer_framebuffer or self.width <= 0 or self.height <= 0:
            return None
        x = max(0, min(self.width - 1, int(float(focus_point[0]) * self.width)))
        y = max(0, min(self.height - 1, int(float(focus_point[1]) * self.height)))
        try:
            glBindFramebuffer(GL_FRAMEBUFFER, self.gbuffer_framebuffer)
            glReadBuffer(GL_COLOR_ATTACHMENT0)
            raw = glReadPixels(x, y, 1, 1, GL_RGBA, GL_FLOAT)
            if isinstance(raw, (bytes, bytearray, memoryview)):
                values = np.frombuffer(raw, dtype=np.float32)
            else:
                values = np.asarray(raw, dtype=np.float32).reshape(-1)
            glBindFramebuffer(GL_FRAMEBUFFER, 0)
            if values.size < 4:
                return None
            depth = float(values[3])
            if not math.isfinite(depth) or depth <= 0.0 or depth >= MAX_DISTANCE * 0.999:
                return None
            return depth
        except Exception as error:
            try:
                glBindFramebuffer(GL_FRAMEBUFFER, 0)
            except Exception:
                pass
            print(f"Autofocus depth readback warning: {error}", flush=True)
            return None

    def _delete_targets(self):
        if self.gbuffer_textures:
            glDeleteTextures(self.gbuffer_textures)
            self.gbuffer_textures = []
        if self.lighting_texture:
            glDeleteTextures([self.lighting_texture])
            self.lighting_texture = 0
        for texture_attr in ("shadow_texture", "reflection_texture", "refraction_texture"):
            texture = getattr(self, texture_attr, 0)
            if texture:
                glDeleteTextures([texture])
                setattr(self, texture_attr, 0)
        if self.current_texture:
            glDeleteTextures([self.current_texture])
            self.current_texture = 0
        if self.history_textures:
            glDeleteTextures(self.history_textures)
            self.history_textures = []
        for framebuffer_attr in ("shadow_framebuffer", "reflection_framebuffer", "refraction_framebuffer"):
            framebuffer = getattr(self, framebuffer_attr, 0)
            if framebuffer:
                glDeleteFramebuffers(1, [framebuffer])
                setattr(self, framebuffer_attr, 0)
        if self.current_framebuffer:
            glDeleteFramebuffers(1, [self.current_framebuffer])
            self.current_framebuffer = 0
        if self.history_framebuffers:
            # PyOpenGL's glDeleteFramebuffers wrapper requires (count, ids).
            # This path is exercised when F12 export resizes the G-buffer from
            # the interactive window resolution to a screenshot tile.
            framebuffer_ids = np.ascontiguousarray(self.history_framebuffers, dtype=np.uint32)
            glDeleteFramebuffers(int(framebuffer_ids.size), framebuffer_ids)
            self.history_framebuffers = []
        self.history_count = 0
        self.history_signature = None

    def close(self):
        try:
            self._delete_targets()
            if self.gbuffer_framebuffer:
                glDeleteFramebuffers(1, [self.gbuffer_framebuffer])
                self.gbuffer_framebuffer = 0
            if self.lighting_framebuffer:
                glDeleteFramebuffers(1, [self.lighting_framebuffer])
                self.lighting_framebuffer = 0
            if self.lighting_program:
                glDeleteProgram(self.lighting_program)
                self.lighting_program = 0
            deleted_reflection_ids = set()
            for program in self.reflection_programs.values():
                if program and int(program) not in deleted_reflection_ids:
                    glDeleteProgram(program)
                    deleted_reflection_ids.add(int(program))
            self.reflection_programs.clear()
            self.reflection_locations_by_kind.clear()
            self.reflection_program = None
            self.reflection_program_kind = None
            for program_attr in ("temporal_program", "shadow_program", "refraction_program"):
                program = getattr(self, program_attr, None)
                if program:
                    glDeleteProgram(program)
                    setattr(self, program_attr, None)
            if self.composite_program:
                glDeleteProgram(self.composite_program)
                self.composite_program = 0
        except Exception as error:
            print(f"G-buffer renderer cleanup warning: {error}")

# =============================================================================
# 8. Runtime state, input, and camera updates
# =============================================================================

@dataclass
class RuntimeState:
    """Mutable flags owned by the interactive application loop."""

    running: bool = True
    mouse_captured: bool = False
    light_grabbed: bool = False
    last_right_click: int = 0
    take_screenshot: bool = False
    fullscreen: bool = False
    # Track function keys physically held so chords such as F1+F3 can select
    # the corresponding normalized 4D diagonal. KEYUP only updates this set;
    # the last selected view remains active after the chord is released.
    axis_keys_held: set[int] = field(default_factory=set)


def toggle_renderer_fullscreen(state: RuntimeState | None = None) -> bool:
    """Toggle fullscreen through SDL2 without recreating the OpenGL context."""
    try:
        from pygame._sdl2.video import Window
        window = Window.from_display_module()
        # pygame._sdl2.video.Window exposes set_fullscreen/set_windowed but
        # does not expose a documented read-only fullscreen property. Track
        # the transition in RuntimeState instead of probing a missing field.
        if state is not None:
            currently_fullscreen = bool(state.fullscreen)
        else:
            surface = pygame.display.get_surface()
            currently_fullscreen = bool(surface and (surface.get_flags() & pygame.FULLSCREEN))
        if currently_fullscreen:
            window.set_windowed()
            active = False
        else:
            window.set_fullscreen(desktop=True)
            active = True
    except Exception as sdl_error:
        try:
            result = pygame.display.toggle_fullscreen()
            if not result:
                raise RuntimeError("SDL display driver declined the fullscreen toggle.")
            surface = pygame.display.get_surface()
            active = bool(surface and (surface.get_flags() & pygame.FULLSCREEN))
        except Exception as display_error:
            print(
                f"Fullscreen toggle failed (SDL2: {sdl_error}; display: {display_error}).",
                flush=True,
            )
            return bool(state.fullscreen) if state is not None else False
    if state is not None:
        state.fullscreen = active
    return active


def set_axis_direction_view(camera, camera_rotation, direction):
    """Face along a normalized 4D direction from the opposite bounding-sphere edge."""
    direction = np.asarray(direction, dtype=np.float64)
    if direction.shape != (4,) or not np.isfinite(direction).all():
        raise ValueError("4D view direction must contain four finite components.")
    direction_length = float(np.linalg.norm(direction))
    if direction_length <= 1e-10:
        raise ValueError("4D view direction cannot be zero.")
    direction = (direction / direction_length).astype(np.float32)
    camera[:] = -direction * max(float(BOUND_RADIUS), 2.5)
    camera_rotation[:, :] = rotation_looking_toward(direction)


def set_axis_combination_view(camera, camera_rotation, axis_indices):
    """Face along the normalized sum of one or more positive 4D coordinate axes."""
    indices = tuple(sorted(set(int(index) for index in axis_indices)))
    if not indices or any(index not in range(4) for index in indices):
        raise ValueError("Select one or more 4D axes from X, Y, Z, and W.")
    direction = np.zeros(4, dtype=np.float32)
    direction[list(indices)] = 1.0
    set_axis_direction_view(camera, camera_rotation, direction)
    return direction / np.linalg.norm(direction)


def handle_events(
    camera,
    camera_rotation,
    light_position,
    state: RuntimeState,
    move_speed: float,
    settings_window: SettingsWindow,
):
    """Process window events and update input state."""
    global CAMERA_FOCUS_POINT, CAMERA_FOCUS_SELECT_REQUESTED, WIDTH, HEIGHT
    for event in pygame.event.get():
        if event.type == pygame.QUIT:
            state.running = False

        elif event.type == pygame.VIDEORESIZE:
            if int(event.w) > 0 and int(event.h) > 0:
                resized_width, resized_height = max(320, int(event.w)), max(240, int(event.h))
                WIDTH, HEIGHT = resized_width, resized_height
                glViewport(0, 0, resized_width, resized_height)
                if settings_window is not None:
                    settings_window.sync_window_dimensions(resized_width, resized_height)

        elif event.type == pygame.MOUSEWHEEL:
            # 0,2 -> up down
            # 1,2 -> left, right
            # 0,3 -> up, 4th
            # 1,3 -> left, 4th
            if pygame.mouse.get_pressed()[1]:
                camera_rotation = apply_rotation(
                    camera_rotation,
                    0,
                    3,
                    event.y * SCROLL_ROTATION_SPEED,
                )
            else:
                camera_rotation = apply_rotation(
                    camera_rotation,
                    1,
                    3,
                    event.y * SCROLL_ROTATION_SPEED,
                )

        elif event.type == pygame.MOUSEBUTTONDOWN:
            if event.button == 1 and CAMERA_FOCUS_SELECT_REQUESTED:
                if state.mouse_captured:
                    state.mouse_captured = False
                    pygame.event.set_grab(False)
                    pygame.mouse.set_visible(True)
                    pygame.mouse.get_rel()
                window_width, window_height = pygame.display.get_window_size()
                CAMERA_FOCUS_POINT = (
                    max(0.0, min(1.0, float(event.pos[0]) / max(window_width, 1))),
                    max(0.0, min(1.0, 1.0 - float(event.pos[1]) / max(window_height, 1))),
                )
                CAMERA_FOCUS_SELECT_REQUESTED = False
                if settings_window is not None:
                    settings_window.focus_point_readout_var.set(
                        f"Focus point: {CAMERA_FOCUS_POINT[0]:.2f}, {CAMERA_FOCUS_POINT[1]:.2f}"
                    )
                    settings_window.status.set("Autofocus point selected.")
                    settings_window.settings_changed = True
            elif event.button == 1 and not state.mouse_captured:
                state.mouse_captured = True
                pygame.event.set_grab(True)
                pygame.mouse.set_visible(False)
                pygame.mouse.get_rel()

            elif event.button == 3:
                now = pygame.time.get_ticks()
                previous_click = state.last_right_click

                if (
                    previous_click != 0
                    and now - previous_click <= DOUBLE_CLICK_MS
                ):
                    light_position[:] = (
                        camera
                        + camera_forward(camera_rotation)
                        * LIGHT_FOLLOW_DISTANCE
                    )

                    state.light_grabbed = False
                    state.last_right_click = 0

                else:
                    state.last_right_click = now
                    state.light_grabbed = True

        elif event.type == pygame.MOUSEBUTTONUP:
            if event.button == 3:
                state.light_grabbed = False

        elif event.type == pygame.KEYUP:
            # Keep the held-key set accurate without changing the selected view:
            # users can release a completed chord and retain its diagonal.
            if event.key in AXIS_VIEW_KEYS:
                state.axis_keys_held.discard(event.key)

        elif event.type == pygame.KEYDOWN:
            if event.key == pygame.K_ESCAPE:
                if state.mouse_captured:
                    state.mouse_captured = False
                    pygame.event.set_grab(False)
                    pygame.mouse.set_visible(True)
                else:
                    state.running = False
            elif event.key == pygame.K_RETURN:
                settings_window.toggle()

            elif event.key == pygame.K_r:
                camera[:] = create_camera_position()
                camera_rotation = np.eye(4, dtype=np.float32)

            elif event.key == pygame.K_F11:
                active = toggle_renderer_fullscreen(state)
                if settings_window is not None:
                    settings_window.status.set("Fullscreen enabled." if active else "Fullscreen disabled.")

            elif event.key in AXIS_VIEW_KEYS:
                # Each held function key contributes one positive coordinate
                # axis. The resulting vector is normalized by the view helper,
                # giving equal-weight diagonals for all 15 non-empty subsets.
                state.axis_keys_held.add(event.key)
                axis_indices = sorted(AXIS_VIEW_KEYS[key] for key in state.axis_keys_held)
                #print(axis_indices, state.axis_keys_held) # on my laptop holding F2 makes the other not register somehow.
                set_axis_combination_view(camera, camera_rotation, axis_indices)
                state.mouse_captured = False
                pygame.event.set_grab(False)
                pygame.mouse.set_visible(True)
                pygame.mouse.get_rel()
                if settings_window is not None:
                    axis_names = ("X", "Y", "Z", "W")
                    combo = " + ".join(axis_names[index] for index in axis_indices)
                    settings_window.status.set(
                        f"Facing normalized +{combo} 4D direction."
                    )

            elif event.key == pygame.K_F12:
                state.take_screenshot = True

            elif event.key in ROTATION_KEYS:
                direction = (
                    -1.0
                    if pygame.key.get_mods() & pygame.KMOD_SHIFT
                    else 1.0
                )

                i, j = ROTATION_KEYS[event.key]

                camera_rotation = apply_rotation(
                    camera_rotation,
                    i,
                    j,
                    KEY_ROTATION_ANGLE * direction,
                )

            elif event.key in (
                pygame.K_PLUS,
                pygame.K_EQUALS,
                pygame.K_KP_PLUS,
            ):
                move_speed = min(
                    move_speed * SPEED_FACTOR,
                    MAX_MOVE_SPEED,
                )

            elif event.key in (
                pygame.K_MINUS,
                pygame.K_KP_MINUS,
            ):
                move_speed = max(
                    move_speed / SPEED_FACTOR,
                    MIN_MOVE_SPEED,
                )

    return camera, camera_rotation, light_position, move_speed


# -----------------------------------------------------------------------------
# Live settings synchronization
# -----------------------------------------------------------------------------

def camera_lens_settings_snapshot() -> dict[str, object]:
    """JSON-friendly current camera/lens controls for profiles and bookmarks."""
    return {
        "CAMERA_DOF_ENABLED": CAMERA_DOF_ENABLED,
        "CAMERA_AUTOFOCUS_ENABLED": CAMERA_AUTOFOCUS_ENABLED,
        "CAMERA_FOCUS_POINT": tuple(CAMERA_FOCUS_POINT),
        "CAMERA_ZOOM": CAMERA_ZOOM,
        "CAMERA_FOCUS_DISTANCE": CAMERA_FOCUS_DISTANCE,
        "CAMERA_APERTURE_RADIUS": CAMERA_APERTURE_RADIUS,
        "CAMERA_DOF_SAMPLES": CAMERA_DOF_SAMPLES,
        "CAMERA_LENS_DISTORTION": CAMERA_LENS_DISTORTION,
        "CAMERA_VIGNETTE": CAMERA_VIGNETTE,
        "CAMERA_CHROMATIC_ABERRATION": CAMERA_CHROMATIC_ABERRATION,
        "CAMERA_EXPOSURE_EV": CAMERA_EXPOSURE_EV,
        "CAMERA_CONTRAST": CAMERA_CONTRAST,
        "CAMERA_SATURATION": CAMERA_SATURATION,
        "CAMERA_TONE_MAPPING": CAMERA_TONE_MAPPING,
    }


def get_settings_snapshot() -> dict[str, object]:
    """Return a consistent snapshot of numeric and appearance settings."""
    snapshot: dict[str, object] = {name: globals()[name] for name in SETTING_NAMES}
    snapshot.update({
        "COLOR_MODE": COLOR_MODE,
        "CUSTOM_COLOR": tuple(CUSTOM_COLOR),
        "ESCAPE_THRESHOLD_MODE": ESCAPE_THRESHOLD_MODE,
        "FRACTAL_TYPE": FRACTAL_TYPE,
        "QUATERNION_Z0": tuple(QUATERNION_Z0),
        "QUATERNION_C": tuple(QUATERNION_C),
        "PALETTE_STYLE": PALETTE_STYLE,
        "PALETTE_POINT": (float(PALETTE_POINT_X), float(PALETTE_POINT_Y), float(PALETTE_POINT_Z), float(PALETTE_POINT_W)),
        "GHOST_PALETTE_STYLE": GHOST_PALETTE_STYLE,
        "WORLD_UP_LOCK": WORLD_UP_LOCK,
        "USER_SPHERE_ENABLED": USER_SPHERE_ENABLED,
        "USER_SPHERE_COLOR": tuple(USER_SPHERE_COLOR),
        "USER_SPHERE_RADIUS": USER_SPHERE_RADIUS,
        "USER_SPHERE_DISTANCE": USER_SPHERE_DISTANCE,
        "DIVIDER_ENABLED": DIVIDER_ENABLED,
        "DIVIDER_POINT": tuple(DIVIDER_POINT),
        "DIVIDER_NORMAL": tuple(DIVIDER_NORMAL),
        "DIVIDER_KEEP_POSITIVE": DIVIDER_KEEP_POSITIVE,
        "ANTI_ALIASING": ANTI_ALIASING,
        "PROJECTION_MODE": PROJECTION_MODE,
        "PROJECTION_MORPH": PROJECTION_MORPH,
        "METALLIC_ENABLED": METALLIC_ENABLED,
        "METALLIC_REFLECTION_STRENGTH": METALLIC_REFLECTION_STRENGTH,
        "METALLIC_GLOSSINESS": METALLIC_GLOSSINESS,
        "MATERIAL_MODE": MATERIAL_MODE,
        "MATERIAL_ROUGHNESS": MATERIAL_ROUGHNESS,
        "MATERIAL_IOR": MATERIAL_IOR,
        "MATERIAL_TRANSMISSION": MATERIAL_TRANSMISSION,
        "GLASS_PATH_STEPS": GLASS_PATH_STEPS,
        "GLASS_ITERATION_CAP": GLASS_ITERATION_CAP,
        "MULTI_BOUNCE_ENABLED": MULTI_BOUNCE_ENABLED,
        "MAX_OPTICAL_BOUNCES": MAX_OPTICAL_BOUNCES,
        "SMOOTH_ESCAPE_COLORING": SMOOTH_ESCAPE_COLORING,
        "SMOOTH_COLOR_SCALE": SMOOTH_COLOR_SCALE,
        "DISTANCE_ESTIMATION_ENABLED": DISTANCE_ESTIMATION_ENABLED,
        "DISTANCE_ESTIMATION_HIT_THRESHOLD": DISTANCE_ESTIMATION_HIT_THRESHOLD,
        "OBJECT_MODE": OBJECT_MODE,
        "COMPLEX_FUNCTION_EXPRESSION": COMPLEX_FUNCTION_EXPRESSION,
        "COMPLEX_GRAPH_COLORING_MODE": COMPLEX_GRAPH_COLORING_MODE,
        "SCENE_AXIS_DISPLAY": SCENE_AXIS_DISPLAY,
        "COMPLEX_GRAPH_INPUT_LINES": COMPLEX_GRAPH_INPUT_LINES,
        "COMPLEX_GRAPH_LINE_DETAIL": COMPLEX_GRAPH_LINE_DETAIL,
        "GHOST_OVERLAY_ENABLED": GHOST_OVERLAY_ENABLED,
        "GHOST_OVERLAY_STRENGTH": GHOST_OVERLAY_STRENGTH,
        "GHOST_OVERLAY_ANGLE": GHOST_OVERLAY_ANGLE,
        "GHOST_OVERLAY_RAY_COUNT": GHOST_OVERLAY_RAY_COUNT,
        "SURFACE_GLOW": SURFACE_GLOW,
        "GEOMETRY_RADIUS": GEOMETRY_RADIUS,
        "GEOMETRY_RADIUS_2": GEOMETRY_RADIUS_2,
        "GEOMETRY_THICKNESS": GEOMETRY_THICKNESS,
        "MENGER_ITERATIONS": MENGER_ITERATIONS,
        "SCENE_OBJECTS": deepcopy(SCENE_OBJECTS),
        "PREVIEW_TRAVERSAL_MODE": PREVIEW_TRAVERSAL_MODE,
        "FLOOR_ENABLED": FLOOR_ENABLED,
        "FLOOR_HEIGHT": FLOOR_HEIGHT,
        "FLOOR_COLOR": tuple(FLOOR_COLOR),
        "FLOOR_MATERIAL_MODE": FLOOR_MATERIAL_MODE,
        "FLOOR_ROUGHNESS": FLOOR_ROUGHNESS,
        "FLOOR_REFLECTION_STRENGTH": FLOOR_REFLECTION_STRENGTH,
        "FLOOR_SHADOWS_ENABLED": FLOOR_SHADOWS_ENABLED,
        "SCREENSHOT_RELATIVE_RESOLUTION_ENABLED": SCREENSHOT_RELATIVE_RESOLUTION_ENABLED,
    })
    snapshot.update(camera_lens_settings_snapshot())
    return snapshot


def apply_changed_settings(locations, previous_settings):
    """Upload only GLSL uniforms whose corresponding settings changed."""
    current = get_settings_snapshot()
    if current == previous_settings:
        return previous_settings

    for setting_name, uniform_name in SHADER_SETTING_UNIFORMS.items():
        if current[setting_name] == previous_settings[setting_name]:
            continue

        value = current[setting_name]
        if setting_name in INTEGER_SETTINGS:
            glUniform1i(locations[uniform_name], int(value))
        else:
            glUniform1f(locations[uniform_name], float(value))

    if current["PROJECTION_MODE"] != previous_settings["PROJECTION_MODE"]:
        glUniform1i(locations["uProjectionMode"], PROJECTION_MODE_IDS[PROJECTION_MODE])
    if current["PROJECTION_MORPH"] != previous_settings["PROJECTION_MORPH"]:
        glUniform1f(locations["uProjectionMorph"], float(PROJECTION_MORPH))
    if current["CAMERA_ZOOM"] != previous_settings["CAMERA_ZOOM"]:
        glUniform1f(locations["uCameraZoom"], float(CAMERA_ZOOM))
    changed_camera_settings = {
        name for name, _uniform, _kind in CAMERA_SHADER_UNIFORM_BINDINGS
        if current[name] != previous_settings[name]
    }
    upload_camera_shader_uniforms(locations, changed_camera_settings)
    if current["COLOR_MODE"] != previous_settings["COLOR_MODE"]:
        glUniform1i(locations["uColorMode"], COLOR_MODE_IDS[COLOR_MODE])
    if current["COMPLEX_GRAPH_COLORING_MODE"] != previous_settings["COMPLEX_GRAPH_COLORING_MODE"]:
        glUniform1i(locations["uComplexGraphColorMode"], COMPLEX_GRAPH_COLORING_MODE_IDS[COMPLEX_GRAPH_COLORING_MODE])
    if current["SCENE_AXIS_DISPLAY"] != previous_settings["SCENE_AXIS_DISPLAY"]:
        glUniform1i(locations["uSceneAxisDisplay"], SCENE_AXIS_DISPLAY_IDS.get(SCENE_AXIS_DISPLAY, 0))
    if current["COMPLEX_GRAPH_INPUT_LINES"] != previous_settings["COMPLEX_GRAPH_INPUT_LINES"]:
        glUniform1i(locations["uComplexGraphInputLines"], int(COMPLEX_GRAPH_INPUT_LINES))
    if current["COMPLEX_GRAPH_LINE_DETAIL"] != previous_settings["COMPLEX_GRAPH_LINE_DETAIL"]:
        glUniform1f(locations["uComplexGraphLineDetail"], float(COMPLEX_GRAPH_LINE_DETAIL))
    if current["ESCAPE_THRESHOLD_MODE"] != previous_settings["ESCAPE_THRESHOLD_MODE"]:
        glUniform1i(locations["uEscapeThresholdMode"], ESCAPE_THRESHOLD_MODE_IDS[ESCAPE_THRESHOLD_MODE])
    if current["FRACTAL_TYPE"] != previous_settings["FRACTAL_TYPE"]:
        glUniform1i(locations["uFractalType"], FRACTAL_TYPE_IDS.get(FRACTAL_TYPE, 0))
    if current["QUATERNION_Z0"] != previous_settings["QUATERNION_Z0"]:
        glUniform4fv(locations["uQuaternionZ0"], 1, np.asarray(QUATERNION_Z0, dtype=np.float32))
    if current["QUATERNION_C"] != previous_settings["QUATERNION_C"]:
        glUniform4fv(locations["uQuaternionC"], 1, np.asarray(QUATERNION_C, dtype=np.float32))
    if current["PALETTE_STYLE"] != previous_settings["PALETTE_STYLE"]:
        glUniform1i(locations["uPaletteStyle"], PALETTE_STYLE_IDS[PALETTE_STYLE])
    if current.get("GHOST_OVERLAY_ENABLED") != previous_settings.get("GHOST_OVERLAY_ENABLED"):
        glUniform1i(locations["uGhostOverlayEnabled"], int(GHOST_OVERLAY_ENABLED))
    if current.get("GHOST_OVERLAY_STRENGTH") != previous_settings.get("GHOST_OVERLAY_STRENGTH"):
        glUniform1f(locations["uGhostOverlayStrength"], float(GHOST_OVERLAY_STRENGTH))
    if current.get("GHOST_OVERLAY_ANGLE") != previous_settings.get("GHOST_OVERLAY_ANGLE"):
        glUniform1f(locations["uGhostOverlayAngle"], float(GHOST_OVERLAY_ANGLE))
    if current.get("GHOST_OVERLAY_RAY_COUNT") != previous_settings.get("GHOST_OVERLAY_RAY_COUNT"):
        glUniform1i(locations["uGhostOverlayRayCount"], int(GHOST_OVERLAY_RAY_COUNT))
    if current.get("SURFACE_GLOW") != previous_settings.get("SURFACE_GLOW"):
        glUniform1f(locations["uSurfaceGlow"], float(SURFACE_GLOW))
    if current["PALETTE_POINT"] != previous_settings["PALETTE_POINT"]:
        glUniform4fv(locations["uPalettePoint"], 1, np.asarray((PALETTE_POINT_X, PALETTE_POINT_Y, PALETTE_POINT_Z, PALETTE_POINT_W), dtype=np.float32))
    if current["GHOST_PALETTE_STYLE"] != previous_settings["GHOST_PALETTE_STYLE"]:
        glUniform1i(locations["uGhostPaletteStyle"], GHOST_PALETTE_STYLE_IDS[GHOST_PALETTE_STYLE])
    if current["USER_SPHERE_ENABLED"] != previous_settings["USER_SPHERE_ENABLED"]:
        glUniform1i(locations["uUserSphereEnabled"], int(USER_SPHERE_ENABLED))
    if current["USER_SPHERE_COLOR"] != previous_settings["USER_SPHERE_COLOR"]:
        glUniform3f(locations["uUserSphereColor"], *USER_SPHERE_COLOR)
    if current["USER_SPHERE_RADIUS"] != previous_settings["USER_SPHERE_RADIUS"]:
        glUniform1f(locations["uUserSphereRadius"], float(USER_SPHERE_RADIUS))
    if current["USER_SPHERE_DISTANCE"] != previous_settings["USER_SPHERE_DISTANCE"]:
        glUniform1f(locations["uUserSphereDistance"], float(USER_SPHERE_DISTANCE))
    if current["DIVIDER_ENABLED"] != previous_settings["DIVIDER_ENABLED"]:
        glUniform1i(locations["uDividerEnabled"], int(DIVIDER_ENABLED))
    if current["DIVIDER_POINT"] != previous_settings["DIVIDER_POINT"]:
        glUniform4fv(locations["uDividerPoint"], 1, np.asarray(DIVIDER_POINT, dtype=np.float32))
    if current["DIVIDER_NORMAL"] != previous_settings["DIVIDER_NORMAL"]:
        glUniform4fv(locations["uDividerNormal"], 1, np.asarray(DIVIDER_NORMAL, dtype=np.float32))
    if current["DIVIDER_KEEP_POSITIVE"] != previous_settings["DIVIDER_KEEP_POSITIVE"]:
        glUniform1i(locations["uDividerKeepPositive"], int(DIVIDER_KEEP_POSITIVE))
    if current["CUSTOM_COLOR"] != previous_settings["CUSTOM_COLOR"]:
        glUniform3f(locations["uMonoColor"], *CUSTOM_COLOR)
    if current["ANTI_ALIASING"] != previous_settings["ANTI_ALIASING"]:
        glUniform1i(locations["uAntiAliasing"], int(ANTI_ALIASING))
    if current["METALLIC_ENABLED"] != previous_settings["METALLIC_ENABLED"]:
        glUniform1i(locations["uMetallicEnabled"], int(METALLIC_ENABLED))
    if current["METALLIC_REFLECTION_STRENGTH"] != previous_settings["METALLIC_REFLECTION_STRENGTH"]:
        glUniform1f(
            locations["uMetallicReflectionStrength"],
            float(METALLIC_REFLECTION_STRENGTH),
        )
    if current["METALLIC_GLOSSINESS"] != previous_settings["METALLIC_GLOSSINESS"]:
        glUniform1f(locations["uMetallicGlossiness"], float(METALLIC_GLOSSINESS))
    if current["MATERIAL_MODE"] != previous_settings["MATERIAL_MODE"]:
        glUniform1i(locations["uMaterialMode"], {"Standard": 0, "Metallic": 1, "Dielectric": 2, "Glass": 3, "Mirror": 4}[MATERIAL_MODE])
    for key, uniform in (("MATERIAL_ROUGHNESS", "uMaterialRoughness"), ("MATERIAL_IOR", "uMaterialIor"), ("MATERIAL_TRANSMISSION", "uMaterialTransmission"), ("SMOOTH_COLOR_SCALE", "uSmoothColorScale")):
        if current[key] != previous_settings[key]:
            glUniform1f(locations[uniform], float(current[key]))
    for key, uniform in (("GLASS_PATH_STEPS", "uGlassPathSteps"), ("GLASS_ITERATION_CAP", "uGlassIterationCap"), ("MAX_OPTICAL_BOUNCES", "uMaxOpticalBounces")):
        if current[key] != previous_settings[key]:
            glUniform1i(locations[uniform], int(current[key]))
    if current["MULTI_BOUNCE_ENABLED"] != previous_settings["MULTI_BOUNCE_ENABLED"]:
        glUniform1i(locations["uMultiBounceEnabled"], int(MULTI_BOUNCE_ENABLED))
    if current["SMOOTH_ESCAPE_COLORING"] != previous_settings["SMOOTH_ESCAPE_COLORING"]:
        glUniform1i(locations["uSmoothEscapeColoring"], int(SMOOTH_ESCAPE_COLORING))
    if current["DISTANCE_ESTIMATION_ENABLED"] != previous_settings["DISTANCE_ESTIMATION_ENABLED"]:
        glUniform1i(locations["uDistanceEstimationEnabled"], int(DISTANCE_ESTIMATION_ENABLED))
    if current["DISTANCE_ESTIMATION_HIT_THRESHOLD"] != previous_settings["DISTANCE_ESTIMATION_HIT_THRESHOLD"]:
        glUniform1f(locations["uDistanceEstimationHitThreshold"], float(DISTANCE_ESTIMATION_HIT_THRESHOLD))
    if current["OBJECT_MODE"] != previous_settings["OBJECT_MODE"]:
        glUniform1i(locations["uObjectMode"], OBJECT_MODE_IDS[OBJECT_MODE])
    if current["MENGER_ITERATIONS"] != previous_settings["MENGER_ITERATIONS"]:
        glUniform1i(locations["uMengerIterations"], int(MENGER_ITERATIONS))
    if current["SCENE_OBJECTS"] != previous_settings["SCENE_OBJECTS"]:
        upload_scene_object_uniforms(locations)
    for key, uniform, uploader in (
        ("FLOOR_ENABLED", "uFloorEnabled", lambda value: glUniform1i(locations["uFloorEnabled"], int(value))),
        ("FLOOR_HEIGHT", "uFloorHeight", lambda value: glUniform1f(locations["uFloorHeight"], float(value))),
        ("FLOOR_ROUGHNESS", "uFloorRoughness", lambda value: glUniform1f(locations["uFloorRoughness"], float(value))),
        ("FLOOR_REFLECTION_STRENGTH", "uFloorReflectionStrength", lambda value: glUniform1f(locations["uFloorReflectionStrength"], float(value))),
        ("FLOOR_SHADOWS_ENABLED", "uFloorShadowsEnabled", lambda value: glUniform1i(locations["uFloorShadowsEnabled"], int(value))),
    ):
        if current[key] != previous_settings[key]:
            uploader(current[key])
    if current["FLOOR_COLOR"] != previous_settings["FLOOR_COLOR"]:
        glUniform3f(locations["uFloorColor"], *FLOOR_COLOR)
    if current["FLOOR_MATERIAL_MODE"] != previous_settings["FLOOR_MATERIAL_MODE"]:
        glUniform1i(locations["uFloorMaterialMode"], FLOOR_MATERIAL_MODE_IDS.get(FLOOR_MATERIAL_MODE, 0))
    for key, uniform in (("GEOMETRY_RADIUS", "uGeometryRadius"),
                         ("GEOMETRY_RADIUS_2", "uGeometryRadius2"),
                         ("GEOMETRY_THICKNESS", "uGeometryThickness")):
        if current[key] != previous_settings[key]:
            glUniform1f(locations[uniform], float(current[key]))
    if (current["PARAMETER_OFFSET_X"] != previous_settings["PARAMETER_OFFSET_X"]
            or current["PARAMETER_OFFSET_Y"] != previous_settings["PARAMETER_OFFSET_Y"]):
        glUniform2f(locations["uParameterOffset"], float(PARAMETER_OFFSET_X), float(PARAMETER_OFFSET_Y))

    return current

def rotation_about_world_axis(axis, angle):
    """Return a 4D rotation matrix rotating the XYZ subspace about an axis."""
    axis = np.asarray(axis, dtype=np.float64)[:3]
    axis_length = float(np.linalg.norm(axis))
    if axis_length <= 1e-10:
        return np.eye(4, dtype=np.float32)
    x, y, z = axis / axis_length
    c = math.cos(angle)
    sn = math.sin(angle)
    one_c = 1.0 - c
    result = np.eye(4, dtype=np.float64)
    result[:3, :3] = np.array([
        [c + x*x*one_c, x*y*one_c - z*sn, x*z*one_c + y*sn],
        [y*x*one_c + z*sn, c + y*y*one_c, y*z*one_c - x*sn],
        [z*x*one_c - y*sn, z*y*one_c + x*sn, c + z*z*one_c],
    ])
    return result.astype(np.float32)


def make_camera_upright(camera_rotation):
    """Remove camera roll using global +Y as up, without changing view direction."""
    result = np.asarray(camera_rotation, dtype=np.float32).copy()
    forward = result[:3, 2].astype(np.float64)
    forward_length = float(np.linalg.norm(forward))
    if forward_length <= 1e-10:
        forward = np.array([0.0, 0.0, 1.0], dtype=np.float64)
    else:
        forward /= forward_length

    world_up = np.array([0.0, 1.0, 0.0], dtype=np.float64)
    right = np.cross(world_up, forward)
    right_length = float(np.linalg.norm(right))
    if right_length <= 1e-8:
        # At the near-vertical look pole, preserve as much of the previous
        # right direction as possible and project it perpendicular to forward.
        right = result[:3, 0].astype(np.float64)
        right -= forward * float(np.dot(right, forward))
        right_length = float(np.linalg.norm(right))
        if right_length <= 1e-8:
            fallback = np.array([1.0, 0.0, 0.0], dtype=np.float64)
            if abs(float(np.dot(fallback, forward))) > 0.9:
                fallback = np.array([0.0, 0.0, 1.0], dtype=np.float64)
            right = fallback - forward * float(np.dot(fallback, forward))
            right_length = float(np.linalg.norm(right))
    right /= max(right_length, 1e-12)
    up = np.cross(forward, right)
    up /= max(float(np.linalg.norm(up)), 1e-12)

    result[:3, 0] = right.astype(np.float32)
    result[:3, 1] = up.astype(np.float32)
    result[:3, 2] = forward.astype(np.float32)
    # The fourth spatial axis remains independent of the XYZ camera attitude.
    result[3, :3] = 0.0
    result[:3, 3] = 0.0
    result[3, 3] = 1.0
    return result


def probe_fractal_movement_distance(program, locations, vao, gbuffer_pipeline,
                                     camera, direction, camera_rotation, light_position,
                                     quality_level=3):
    """Trace one exact 4D movement ray with the primary GPU marcher.

    Returns the first fractal hit distance, or None for a miss/non-fractal hit.
    The 1x1 probe reuses the active scene program and does not compile another shader.
    """
    if (OBJECT_MODE != "Fractal" or gbuffer_pipeline is None
            or not getattr(gbuffer_pipeline, "enabled", False)):
        return None
    probe_location = locations.get("uMovementProbeEnabled", -1)
    direction_location = locations.get("uMovementProbeDirection", -1)
    if probe_location < 0 or direction_location < 0:
        return None
    direction = np.asarray(direction, dtype=np.float32).reshape(4)
    length = float(np.linalg.norm(direction))
    if length <= 1e-8:
        return None
    direction /= length
    try:
        glBindFramebuffer(GL_FRAMEBUFFER, gbuffer_pipeline.gbuffer_framebuffer)
        # Preserve the five G-buffer draw attachments configured by ensure_size().
        glViewport(0, 0, 1, 1)
        glClear(GL_COLOR_BUFFER_BIT)
        glUseProgram(program)
        upload_frame_uniforms(locations, camera, camera_rotation, light_position, 1, 1)
        # Safety probes must not use the reduced interactive preview budgets;
        # otherwise a low-quality preview could miss a thin surface and permit
        # the camera to cross it. Restore the current preview limits afterwards.
        if quality_level == 0:
            restore_iteration = min(MAX_ITERATION, 72)
            restore_steps = min(MAX_STEPS, 100)
        elif quality_level == 1:
            restore_iteration = min(MAX_ITERATION, max(128, MAX_ITERATION // 3))
            restore_steps = min(MAX_STEPS, max(180, MAX_STEPS // 3))
        elif quality_level == 2:
            restore_iteration = min(MAX_ITERATION, max(220, (MAX_ITERATION * 3) // 4))
            restore_steps = min(MAX_STEPS, max(300, (MAX_STEPS * 3) // 4))
        else:
            restore_iteration = MAX_ITERATION
            restore_steps = MAX_STEPS
        if OBJECT_MODE != "Fractal":
            restore_steps = GEOMETRY_RENDER_STEP_BUDGET
        glUniform1i(locations["uMaxIteration"], int(MAX_ITERATION))
        glUniform1i(locations["uMaxSteps"], int(MAX_STEPS))
        glUniform1f(locations["uPreviewStepScale"], 1.0)
        glUniform1f(locations["uPreviewLengthScale"], 1.0)
        glUniform1i(probe_location, 1)
        glUniform4fv(direction_location, 1, direction)
        glBindVertexArray(vao)
        glDrawArrays(GL_TRIANGLES, 0, 6)
        glReadBuffer(GL_COLOR_ATTACHMENT0)
        raw = glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT)
        if isinstance(raw, (bytes, bytearray, memoryview)):
            values = np.frombuffer(raw, dtype=np.float32)
        else:
            values = np.asarray(raw, dtype=np.float32).reshape(-1)
        if values.size < 2:
            return None
        distance, material_class = float(values[0]), float(values[1])
        if (not math.isfinite(distance) or not math.isfinite(material_class)
                or material_class < -0.5 or distance <= 0.0
                or distance >= MAX_DISTANCE * 0.999):
            return None
        return distance
    finally:
        try:
            glUniform1i(probe_location, 0)
            glUniform1i(locations["uMaxIteration"], int(restore_iteration))
            glUniform1i(locations["uMaxSteps"], int(restore_steps))
            if OBJECT_MODE == "Fractal" and quality_level < 2:
                if PREVIEW_TRAVERSAL_MODE == "Larger steps (same range)":
                    restore_step_scale = max(1.0, float(MAX_STEPS) / max(float(restore_steps), 1.0))
                    restore_length_scale = 1.0
                else:
                    restore_step_scale = 1.0
                    restore_length_scale = max(0.05, min(1.0, float(restore_steps) / max(float(MAX_STEPS), 1.0)))
            else:
                restore_step_scale = 1.0
                restore_length_scale = 1.0
            glUniform1f(locations["uPreviewStepScale"], float(restore_step_scale))
            glUniform1f(locations["uPreviewLengthScale"], float(restore_length_scale))
            glBindFramebuffer(GL_FRAMEBUFFER, 0)
            window_width, window_height = pygame.display.get_window_size()
            glViewport(0, 0, max(1, window_width), max(1, window_height))
            glBindVertexArray(0)
        except Exception:
            pass


def update_camera(
    camera,
    camera_rotation,
    move_speed,
    dt,
    mouse_captured,
    distance_probe=None,
):
    """Apply movement/look; Shift movement is capped before a probed fractal hit."""
    keys = pygame.key.get_pressed()
    if WORLD_UP_LOCK:
        # Also straighten a view that was rolled before the option was enabled.
        camera_rotation = make_camera_upright(camera_rotation)

    movement = np.zeros(4, dtype=np.float32)
    if keys[pygame.K_w]: movement[2] += 1.0
    if keys[pygame.K_s]: movement[2] -= 1.0
    if keys[pygame.K_d]: movement[0] += 1.0
    if keys[pygame.K_a]: movement[0] -= 1.0
    if keys[pygame.K_SPACE]: movement[1] += 1.0
    if keys[pygame.K_c]: movement[1] -= 1.0
    if keys[pygame.K_e]: movement[3] += 1.0
    if keys[pygame.K_q]: movement[3] -= 1.0

    movement_length = float(np.linalg.norm(movement))
    if movement_length > 0.0:
        movement /= movement_length
        if WORLD_UP_LOCK:
            # Ground-plane forward/right stay level even while looking up/down.
            world_up = np.array([0.0, 1.0, 0.0, 0.0], dtype=np.float32)
            horizontal_forward = camera_forward(camera_rotation).astype(np.float32)
            horizontal_forward[1] = 0.0
            horizontal_length = float(np.linalg.norm(horizontal_forward[:3]))
            if horizontal_length <= 1e-8:
                horizontal_forward = np.array([0.0, 0.0, 1.0, 0.0], dtype=np.float32)
            else:
                horizontal_forward /= horizontal_length
            right3 = np.cross(world_up[:3], horizontal_forward[:3])
            right_length = float(np.linalg.norm(right3))
            if right_length <= 1e-8:
                right3 = np.array([1.0, 0.0, 0.0], dtype=np.float32)
            else:
                right3 /= right_length
            right = np.array([right3[0], right3[1], right3[2], 0.0], dtype=np.float32)
            fourth_axis = np.array([0.0, 0.0, 0.0, 1.0], dtype=np.float32)
            world_movement = (
                right * movement[0]
                + world_up * movement[1]
                + horizontal_forward * movement[2]
                + fourth_axis * movement[3]
            )
            world_length = float(np.linalg.norm(world_movement))
            if world_length > 1e-8:
                world_movement /= world_length
        else:
            # Original behavior: movement follows the camera's screen-relative axes.
            world_movement = camera_rotation @ movement

        travel_distance = float(move_speed) * float(dt)
        shift_pressed = bool(keys[pygame.K_LSHIFT] or keys[pygame.K_RSHIFT])
        if shift_pressed and distance_probe is not None and OBJECT_MODE == "Fractal":
            try:
                hit_distance = distance_probe(camera.copy(), world_movement.copy())
            except Exception as probe_error:
                hit_distance = None
                print(f"Safe-movement distance probe failed; using normal movement: {probe_error}", flush=True)
            if hit_distance is not None and math.isfinite(float(hit_distance)):
                # Stop just before the first fractal surface. A ray miss (or a
                # floor/light/background hit) returns None and keeps default speed.
                clearance = max(0.0, 2.0 * float(STEP_SIZE), 0.001 * float(hit_distance))
                travel_distance = min(travel_distance, max(0.0, float(hit_distance) - clearance))
        camera += world_movement * travel_distance

    def rotate_yaw(angle):
        nonlocal camera_rotation
        if WORLD_UP_LOCK:
            # Global Y yaw: side-to-side look never rolls the screen.
            yaw = rotation4(0, 2, angle)
            camera_rotation = yaw @ camera_rotation
        else:
            camera_rotation = apply_rotation(camera_rotation, 0, 2, angle)

    def rotate_pitch(angle):
        nonlocal camera_rotation
        if WORLD_UP_LOCK:
            # Rotate around the current camera-right vector, not the global Z axis.
            right_axis = camera_rotation[:3, 0].copy()
            pitch = rotation_about_world_axis(right_axis, angle)
            camera_rotation = pitch @ camera_rotation
            camera_rotation = make_camera_upright(camera_rotation)
        else:
            camera_rotation = apply_rotation(camera_rotation, 1, 2, angle)

    # Arrow-key look: default remains screen-relative; locked mode uses world-up.
    if keys[pygame.K_LEFT]:
        rotate_yaw(ROTATION_SPEED * dt)
    if keys[pygame.K_RIGHT]:
        rotate_yaw(-ROTATION_SPEED * dt)
    if keys[pygame.K_UP]:
        rotate_pitch(ROTATION_SPEED * dt)
    if keys[pygame.K_DOWN]:
        rotate_pitch(-ROTATION_SPEED * dt)

    if mouse_captured:
        dx, dy = pygame.mouse.get_rel()
        rotate_yaw(-dx * MOUSE_SENSITIVITY)
        rotate_pitch(dy * MOUSE_SENSITIVITY)

    if WORLD_UP_LOCK:
        camera_rotation = make_camera_upright(camera_rotation)
    return camera, camera_rotation


def update_light(light_position, camera, camera_rotation, grabbed):
    """Attach the light to the camera while the right button is held."""
    if grabbed:
        light_position[:] = (
            camera
            + camera_forward(camera_rotation) * LIGHT_FOLLOW_DISTANCE
        )

    return light_position


# =============================================================================
# 9. Interactive rendering and PNG output
# =============================================================================

class PerformanceDiagnostics:
    """Low-overhead CPU/GPU timing with asynchronous timer-query polling."""
    def __init__(self):
        self.cpu_ms = 0.0
        self.gpu_ms = None
        self._cpu_ema = None
        self._gpu_ema = None
        self._query_ids = []
        self._pending = []
        self._next_query = 0
        self._active_query = None
        self._last_log = time.perf_counter()
        self._log_path = PERFORMANCE_LOG_PATH
        self._gpu_available = False
        # Create the CSV and header immediately so the printed path exists even
        # before the first completed frame (or if rendering later stalls).
        try:
            self._log_path.parent.mkdir(parents=True, exist_ok=True)
            if not self._log_path.exists():
                with self._log_path.open("w", newline="", encoding="utf-8") as stream:
                    csv.writer(stream).writerow(("timestamp", "cpu_frame_ms_ema", "gpu_frame_ms_ema"))
        except Exception as error:
            print(f"Performance log initialization skipped: {error}")
        if not PERFORMANCE_DIAGNOSTICS_ENABLED or _gl is None:
            return
        try:
            required = ("glGenQueries", "glBeginQuery", "glEndQuery", "glGetQueryObjectiv", "glGetQueryObjectui64v")
            if not all(callable(getattr(_gl, name, None)) for name in required):
                return
            self._query_ids = [int(np.asarray(_gl.glGenQueries(1)).reshape(-1)[0].item())
                               for _ in range(4)]
            self._gpu_available = all(self._query_ids)
        except Exception:
            self._query_ids = []
            self._gpu_available = False

    def begin_gpu(self):
        if not self._gpu_available or self._active_query is not None:
            return
        self.poll_gpu()
        pending_ids = {item[0] for item in self._pending}
        for offset in range(len(self._query_ids)):
            index = (self._next_query + offset) % len(self._query_ids)
            query = self._query_ids[index]
            if query not in pending_ids:
                try:
                    _gl.glBeginQuery(getattr(_gl, "GL_TIME_ELAPSED", 0x88BF), query)
                    self._active_query = query
                    self._next_query = (index + 1) % len(self._query_ids)
                except Exception:
                    self._gpu_available = False
                return

    def end_gpu(self):
        if self._active_query is None:
            return
        try:
            _gl.glEndQuery(getattr(_gl, "GL_TIME_ELAPSED", 0x88BF))
            self._pending.append((self._active_query, time.perf_counter()))
        except Exception:
            self._gpu_available = False
        self._active_query = None

    def poll_gpu(self):
        if not self._gpu_available:
            return
        remaining = []
        for query, submitted in self._pending:
            try:
                ready = _gl.glGetQueryObjectiv(query, getattr(_gl, "GL_QUERY_RESULT_AVAILABLE", 0x8867))
                if ready:
                    nanoseconds = int(_gl.glGetQueryObjectui64v(query, getattr(_gl, "GL_QUERY_RESULT", 0x8866)))
                    self.gpu_ms = nanoseconds / 1_000_000.0
                    self._gpu_ema = self.gpu_ms if self._gpu_ema is None else 0.18 * self.gpu_ms + 0.82 * self._gpu_ema
                else:
                    remaining.append((query, submitted))
            except Exception:
                self._gpu_available = False
                break
        self._pending = remaining

    def record_cpu(self, elapsed_ms):
        self.cpu_ms = float(elapsed_ms)
        self._cpu_ema = self.cpu_ms if self._cpu_ema is None else 0.18 * self.cpu_ms + 0.82 * self._cpu_ema
        now = time.perf_counter()
        if now - self._last_log >= 1.0:
            self._last_log = now
            try:
                self._log_path.parent.mkdir(parents=True, exist_ok=True)
                new_file = not self._log_path.exists()
                with self._log_path.open("a", newline="", encoding="utf-8") as stream:
                    writer = csv.writer(stream)
                    if new_file:
                        writer.writerow(("timestamp", "cpu_frame_ms_ema", "gpu_frame_ms_ema"))
                    writer.writerow((datetime.now().isoformat(timespec="seconds"),
                                     f"{self._cpu_ema:.3f}",
                                     "" if self._gpu_ema is None else f"{self._gpu_ema:.3f}"))
            except Exception as error:
                print(f"Performance log write skipped: {error}")

    def caption(self):
        self.poll_gpu()
        cpu = "?" if self._cpu_ema is None else f"{self._cpu_ema:.1f}ms CPU"
        gpu = "GPU n/a" if self._gpu_ema is None else f"{self._gpu_ema:.1f}ms GPU"
        return f"{cpu} | {gpu}"

    def close(self):
        if _gl is not None:
            for query in self._query_ids:
                try:
                    _gl.glDeleteQueries(1, [query])
                except Exception:
                    pass
        self._query_ids.clear()


def _temporal_settings_signature(camera, rotation, light_position, width, height, program):
    """Stable reset key: any camera, light, render setting, or size change resets history."""
    digest = hashlib.sha256()
    digest.update(np.asarray(camera, dtype=np.float64).tobytes())
    digest.update(np.asarray(rotation, dtype=np.float64).tobytes())
    digest.update(np.asarray(light_position, dtype=np.float64).tobytes())
    digest.update(f"{int(width)}x{int(height)}|program={int(program)}".encode("ascii"))
    # Module-level uppercase configuration values are the authoritative render
    # settings updated by the settings UI. Include scalar/tuple/list/dict values.
    for name, value in sorted(globals().items()):
        if not name.isupper() or name.startswith("GL_"):
            continue
        if isinstance(value, (bool, int, float, str, tuple, list, dict)):
            try:
                digest.update(name.encode("utf-8"))
                digest.update(repr(value).encode("utf-8"))
            except Exception:
                pass
    return digest.digest()



_FORWARD_FALLBACK_PROGRAMS = {}

def get_forward_fallback_program(variant: str, uniform_names):
    """Compile and cache the legacy forward renderer only after a G-buffer failure."""
    cached = _FORWARD_FALLBACK_PROGRAMS.get(variant)
    if cached is not None:
        return cached
    print(f"Preparing lazy legacy-forward fallback for {variant}…", flush=True)
    program = create_shader_program(variant, pass_kind="forward")
    names = tuple(uniform_names)
    locations = get_uniform_locations(program, names, strict=False)
    glUseProgram(program)
    set_fixed_uniforms(locations)
    _FORWARD_FALLBACK_PROGRAMS[variant] = (program, locations)
    print(f"Legacy-forward fallback ready: {variant}", flush=True)
    return program, locations


def render_frame(
    program,
    vao,
    locations,
    camera,
    camera_rotation,
    light_position,
    diagnostics=None,
    camera_postprocess=None,
    gbuffer_pipeline=None,
    shader_variant="default",
    settings_window=None,
):
    """Render primary G-buffer, deferred lighting, optics, then optional camera DOF."""
    frame_started = time.perf_counter()
    width, height = pygame.display.get_window_size()
    width = max(width, 1)
    height = max(height, 1)

    glUseProgram(program)
    upload_frame_uniforms(locations, camera, camera_rotation, light_position, width, height)
    if diagnostics is not None:
        diagnostics.begin_gpu()

    # Metal/mirror/dielectric reflections now have their own compact G-buffer
    # pass that traces the fractal with DE. Glass still needs the legacy forward
    # path because its through-fractal transmission branch is not G-buffer based.
    fractal_de_optics = bool(
        OBJECT_MODE == "Fractal" and DISTANCE_ESTIMATION_ENABLED
        and MATERIAL_MODE == "Glass"
    )
    multi_object_true_optics = bool(
        OBJECT_MODE == "Multi-Object Scene" and MULTI_BOUNCE_ENABLED
        and gbuffer_pipeline is not None
        and gbuffer_pipeline._active_optical_paths()[0]
    )
    use_multipass = bool(
        GBUFFER_MULTIPASS_ENABLED and gbuffer_pipeline is not None
        and getattr(gbuffer_pipeline, "enabled", True)
        and not fractal_de_optics and not multi_object_true_optics
    )
    use_dof_pass = bool(CAMERA_DOF_ENABLED and camera_postprocess is not None)
    if use_multipass:
        try:
            gbuffer_pipeline.render(
                program, vao, locations, camera, camera_rotation, light_position,
                width, height, camera_postprocess=camera_postprocess, use_dof=use_dof_pass,
                temporal_aa=TEMPORAL_AA_ENABLED,
                temporal_signature=_temporal_settings_signature(
                    camera, camera_rotation, light_position, width, height, program
                ),
                variant=shader_variant,
                autofocus=CAMERA_AUTOFOCUS_ENABLED,
            )
            focus_ui_visible = False
            if settings_window is not None:
                try:
                    focus_ui_visible = (
                        settings_window.window.state() not in ("withdrawn", "iconic")
                        and bool(settings_window.window.winfo_viewable())
                    )
                except tk.TclError:
                    focus_ui_visible = False
            if CAMERA_AUTOFOCUS_ENABLED and settings_window is not None:
                now = time.perf_counter()
                if now - settings_window._last_focus_readback_time >= 0.25:
                    settings_window._last_focus_readback_time = now
                    focus_depth = gbuffer_pipeline.read_focus_distance(CAMERA_FOCUS_POINT)
                    if focus_depth is None:
                        if focus_ui_visible:
                            settings_window.focus_distance_readout_var.set(
                                "Autofocus distance: no hit (manual fallback)"
                            )
                    else:
                        # Keep the manual value synchronized with the actual
                        # G-buffer depth at the selected autofocus point. This
                        # also supplies the correct fallback if that ray later misses.
                        global CAMERA_FOCUS_DISTANCE, CAMERA_FOCUS_DISTANCE_MIN, CAMERA_FOCUS_DISTANCE_MAX
                        CAMERA_FOCUS_DISTANCE = max(CAMERA_FOCUS_DISTANCE_MIN, min(CAMERA_FOCUS_DISTANCE_MAX, float(focus_depth)))
                        settings_window.camera_focus_distance_var.set(CAMERA_FOCUS_DISTANCE)
                        settings_window._update_camera_lens_labels()
                        if focus_ui_visible:
                            settings_window.focus_distance_readout_var.set(
                                f"Autofocus distance: {focus_depth:.4f} units"
                            )
        except Exception as error:
            # Keep the application usable if an Intel/older driver rejects an
            # RGBA16F attachment or one of the optional screen-space passes.
            gbuffer_pipeline.enabled = False
            gbuffer_pipeline.history_count = 0
            gbuffer_pipeline.history_signature = None
            print(f"G-buffer pass failed; switching to the forward renderer for this frame: {error}", flush=True)
            use_multipass = False
    if not use_multipass:
        # The active primary shader is compile-time G-buffer-only. Load a separate
        # legacy-forward program only if the multipass path actually fails.
        if GBUFFER_MULTIPASS_ENABLED:
            fallback_program, fallback_locations = get_forward_fallback_program(
                shader_variant, locations.keys()
            )
            program, locations = fallback_program, fallback_locations
            glUseProgram(program)
            set_fixed_uniforms(locations)
            upload_frame_uniforms(locations, camera, camera_rotation, light_position, width, height)
        else:
            glUseProgram(program)
        if locations.get("uGBufferPass", -1) >= 0:
            glUniform1i(locations["uGBufferPass"], 0)
        if use_dof_pass:
            camera_postprocess.begin_scene(width, height)
        else:
            glBindFramebuffer(GL_FRAMEBUFFER, 0)
            glViewport(0, 0, width, height)
            glClear(GL_COLOR_BUFFER_BIT)
        glBindVertexArray(vao)
        glDrawArrays(GL_TRIANGLES, 0, 6)
        if use_dof_pass:
            camera_postprocess.composite(
                vao, width, height, CAMERA_FOCUS_DISTANCE, CAMERA_APERTURE_RADIUS,
                CAMERA_DOF_SAMPLES, enabled=True, target_framebuffer=0,
                autofocus=CAMERA_AUTOFOCUS_ENABLED, focus_point=CAMERA_FOCUS_POINT,
                max_focus_distance=MAX_DISTANCE,
            )
        glBindVertexArray(0)

    if diagnostics is not None:
        diagnostics.end_gpu()
    pygame.display.flip()
    if diagnostics is not None:
        diagnostics.record_cpu((time.perf_counter() - frame_started) * 1000.0)


# -----------------------------------------------------------------------------
# Streaming PNG assembly
# -----------------------------------------------------------------------------

def write_png_chunk(file, chunk_type, data):
    """Write one correctly formatted PNG chunk."""
    file.write(struct.pack(">I", len(data)))
    file.write(chunk_type)
    file.write(data)

    crc = zlib.crc32(chunk_type)
    crc = zlib.crc32(data, crc)
    file.write(struct.pack(">I", crc & 0xFFFFFFFF))


def assemble_tiles_to_png(
    tile_directory,
    filename,
    width,
    height,
    tile_size,
    columns,
):
    """Assemble top-left-indexed RGB tiles into a PNG."""

    tile_rows = math.ceil(height / tile_size)

    filename = Path(filename)
    temporary_filename = filename.with_name(filename.name + ".partial")
    try:
        with open(temporary_filename, "wb") as output:
            output.write(b"\x89PNG\r\n\x1a\n")

            ihdr = struct.pack(
                ">IIBBBBB",
                width, height, 8, 2, 0, 0, 0
            )
            write_png_chunk(output, b"IHDR", ihdr)

            compressor = zlib.compressobj(level=1)
            idat_buffer = bytearray()
            idat_chunk_size = 1024 * 1024

            def write_compressed(data):
                idat_buffer.extend(compressor.compress(data))

                while len(idat_buffer) >= idat_chunk_size:
                    chunk = bytes(idat_buffer[:idat_chunk_size])
                    del idat_buffer[:idat_chunk_size]
                    write_png_chunk(output, b"IDAT", chunk)

            for tile_row in range(tile_rows):
                tiles = []

                try:
                    for column in range(columns):
                        tile_path = (
                            tile_directory
                            / f"tile_{column}_{tile_row}.png"
                        )

                        with Image.open(tile_path) as source:
                            tile = source.convert("RGB")

                        expected_width = min(
                            tile_size,
                            width - column * tile_size,
                        )
                        expected_height = min(
                            tile_size,
                            height - tile_row * tile_size,
                        )

                        if tile.size != (
                            expected_width,
                            expected_height,
                        ):
                            tile.close()
                            raise ValueError(
                                f"Unexpected tile dimensions: {tile_path}"
                            )

                        tiles.append(tile)

                    tile_data = [tile.tobytes() for tile in tiles]
                    tile_widths = [tile.width for tile in tiles]
                    strip_height = tiles[0].height

                    # Write each scanline exactly once.
                    for local_y in range(strip_height):
                        row = bytearray(b"\x00")

                        for data, tile_width in zip(
                            tile_data, tile_widths
                        ):
                            start = local_y * tile_width * 3
                            end = start + tile_width * 3
                            row.extend(data[start:end])

                        write_compressed(row)

                finally:
                    for tile in tiles:
                        tile.close()

                print(
                    f"\rAssembling PNG: "
                    f"{tile_row + 1}/{tile_rows}",
                    end="",
                    flush=True,
                )

            idat_buffer.extend(compressor.flush())

            while idat_buffer:
                chunk = bytes(idat_buffer[:idat_chunk_size])
                del idat_buffer[:idat_chunk_size]
                write_png_chunk(output, b"IDAT", chunk)

            write_png_chunk(output, b"IEND", b"")

        temporary_filename.replace(filename)
    except Exception:
        try:
            temporary_filename.unlink(missing_ok=True)
        except OSError:
            pass
        raise

    print(f"\nFinal PNG saved to: {filename.resolve()}")

# -----------------------------------------------------------------------------
# Tiled high-resolution screenshot rendering
# -----------------------------------------------------------------------------

def _sample_rgba_bilinear(frame, x, y):
    """Bilinearly sample a float RGBA memmap with edge clamping."""
    height, width = frame.shape[:2]
    x = np.clip(x, 0.0, width - 1.0)
    y = np.clip(y, 0.0, height - 1.0)
    x0 = np.floor(x).astype(np.int32)
    y0 = np.floor(y).astype(np.int32)
    x1 = np.minimum(x0 + 1, width - 1)
    y1 = np.minimum(y0 + 1, height - 1)
    fx = (x - x0)[..., None]
    fy = (y - y0)[..., None]
    top_left = frame[y0, x0].astype(np.float32)
    top_right = frame[y0, x1].astype(np.float32)
    bottom_left = frame[y1, x0].astype(np.float32)
    bottom_right = frame[y1, x1].astype(np.float32)
    top = top_left * (1.0 - fx) + top_right * fx
    bottom = bottom_left * (1.0 - fx) + bottom_right * fx
    return top * (1.0 - fy) + bottom * fy


def _sample_camera_filtered_scene(frame, x, y, width, height):
    """Sample the assembled raw scene and apply the G-buffer color pipeline.

    x/y are output-image coordinates. Lens distortion is inverted as a source
    lookup here; exposure, saturation, contrast, tone mapping and vignette are
    applied at the destination pixel, matching the former G-buffer composite.
    """
    screen_x = ((x + 0.5) / width * 2.0 - 1.0) * (width / height)
    screen_y = 1.0 - 2.0 * (y + 0.5) / height
    radius_squared = screen_x * screen_x + screen_y * screen_y
    distortion_factor = 1.0 + float(CAMERA_LENS_DISTORTION) * radius_squared * 0.18
    source_x = (screen_x * distortion_factor / (width / height) + 1.0) * 0.5 * width - 0.5
    source_y = (1.0 - screen_y * distortion_factor) * 0.5 * height - 0.5
    scene_sample = _sample_rgba_bilinear(frame, source_x, source_y)

    color = np.maximum(scene_sample[..., :3], 0.0)
    color *= 2.0 ** float(CAMERA_EXPOSURE_EV)
    luminance = np.sum(
        color * np.asarray((0.2126, 0.7152, 0.0722), dtype=np.float32),
        axis=-1,
        keepdims=True,
    )
    color = luminance + (color - luminance) * float(CAMERA_SATURATION)
    color = np.maximum((color - 0.18) * float(CAMERA_CONTRAST) + 0.18, 0.0)

    if CAMERA_TONE_MAPPING == "Reinhard":
        color = color / (1.0 + color)
    elif CAMERA_TONE_MAPPING == "ACES-inspired":
        color = np.clip(
            (color * (2.51 * color + 0.03))
            / (color * (2.43 * color + 0.59) + 0.14),
            0.0,
            1.0,
        )

    if CAMERA_VIGNETTE > 1e-8:
        uv_x = (x + 0.5) / width
        uv_y = (y + 0.5) / height
        vignette_x = (uv_x * 2.0 - 1.0) * (width / height)
        vignette_y = uv_y * 2.0 - 1.0
        corner_radius = np.sqrt(vignette_x * vignette_x + vignette_y * vignette_y)
        corner_radius /= max(math.hypot(width / height, 1.0), 1e-6)
        edge_t = np.clip((corner_radius - 0.25) / 0.75, 0.0, 1.0)
        edge = edge_t * edge_t * (3.0 - 2.0 * edge_t)
        color *= (1.0 - float(CAMERA_VIGNETTE) * edge)[..., None]

    color = np.nan_to_num(color, nan=0.0, posinf=1.0, neginf=0.0)
    return np.concatenate((color, scene_sample[..., 3:4]), axis=-1)


def _write_png_itxt(file, keyword, text):
    """Write an uncompressed UTF-8 PNG iTXt metadata chunk."""
    keyword_bytes = str(keyword).encode("latin-1")
    if not keyword_bytes or len(keyword_bytes) > 79 or b"\x00" in keyword_bytes:
        raise ValueError("PNG iTXt keyword must be 1..79 Latin-1 bytes without NUL.")
    # keyword NUL, compression flag, method, language NUL, translated keyword NUL, UTF-8 text
    payload = keyword_bytes + b"\x00\x00\x00\x00\x00" + text.encode("utf-8")
    write_png_chunk(file, b"iTXt", payload)


def assemble_and_postprocess_float_tiles(
    tile_directory, filename, width, height, tile_size, columns,
    settings_window=None, *, canvas_width=None, canvas_height=None,
    offset_x=0, offset_y=0, metadata=None,
):
    """Assemble raw view tiles, apply camera effects globally, and pad to canvas."""
    import os

    raw_path = Path(tile_directory) / "assembled_rgba.f16"
    frame = None
    canvas_width = int(canvas_width if canvas_width is not None else width)
    canvas_height = int(canvas_height if canvas_height is not None else height)
    offset_x, offset_y = max(0, int(offset_x)), max(0, int(offset_y))
    if offset_x + width > canvas_width or offset_y + height > canvas_height:
        raise ValueError("Screenshot view rectangle does not fit inside the output canvas.")
    tile_rows = math.ceil(height / tile_size)
    try:
        frame = np.memmap(raw_path, dtype=np.float16, mode="w+", shape=(height, width, 4))
        for tile_row in range(tile_rows):
            for column in range(columns):
                tile_path = Path(tile_directory) / f"tile_{column}_{tile_row}.npy"
                tile = np.load(tile_path, mmap_mode="r", allow_pickle=False)
                x = column * tile_size
                y = tile_row * tile_size
                tile_height, tile_width = tile.shape[:2]
                frame[y:y + tile_height, x:x + tile_width] = tile
                del tile

            if settings_window is not None:
                settings_window.update()
                if settings_window.export_cancel_requested:
                    settings_window.export_cancel_requested = False
                    raise ExportCancelled("Export cancelled during screenshot assembly.")
        frame.flush()

        # Process the assembled image in strips. The disk-backed RGBA16F canvas
        # keeps the complete depth/color field available without a full RAM copy.
        temporary_png = Path(filename).with_name(Path(filename).name + ".partial")
        compressor = zlib.compressobj(level=1)
        idat_buffer = bytearray()
        with open(temporary_png, "wb") as output:
            output.write(b"\x89PNG\r\n\x1a\n")
            write_png_chunk(output, b"IHDR", struct.pack(">IIBBBBB", canvas_width, canvas_height, 8, 2, 0, 0, 0))
            if metadata is not None:
                _write_png_itxt(output, "MandelJuliaMetadata", json.dumps(metadata, ensure_ascii=False, separators=(",", ":")))

            def emit_compressed(data):
                idat_buffer.extend(compressor.compress(data))
                while len(idat_buffer) >= 1024 * 1024:
                    chunk = bytes(idat_buffer[:1024 * 1024])
                    del idat_buffer[:1024 * 1024]
                    write_png_chunk(output, b"IDAT", chunk)

            black_scanline = b"\x00" + (b"\x00" * (canvas_width * 3))
            for _ in range(offset_y):
                emit_compressed(black_scanline)

            stripe_height = max(1, min(48, 2_000_000 // max(width, 1)))
            x_line = np.arange(width, dtype=np.float32)[None, :]
            dof_enabled = bool(CAMERA_DOF_ENABLED and CAMERA_APERTURE_RADIUS > 1e-8)
            focus_distance = float(CAMERA_FOCUS_DISTANCE)
            if dof_enabled and CAMERA_AUTOFOCUS_ENABLED:
                focus_x = min(width - 1.0, max(0.0, float(CAMERA_FOCUS_POINT[0]) * width - 0.5))
                focus_y = min(height - 1.0, max(0.0, (1.0 - float(CAMERA_FOCUS_POINT[1])) * height - 0.5))
                focus_sample = _sample_camera_filtered_scene(
                    frame, np.asarray([[focus_x]], dtype=np.float32),
                    np.asarray([[focus_y]], dtype=np.float32), width, height,
                )[0, 0, 3]
                if 0.0 < focus_sample < float(MAX_DISTANCE) * 0.999:
                    focus_distance = float(focus_sample)
            sample_count = int(CAMERA_DOF_SAMPLES) if CAMERA_DOF_SAMPLES in (4, 6, 8) else 4
            chromatic_strength = float(CAMERA_CHROMATIC_ABERRATION)

            for y_start in range(0, height, stripe_height):
                y_end = min(height, y_start + stripe_height)
                y_line = np.arange(y_start, y_end, dtype=np.float32)[:, None]
                center = _sample_camera_filtered_scene(frame, x_line, y_line, width, height)
                color = center[..., :3]
                depth = center[..., 3]

                # Match the camera post shader: color grading/vignette is already
                # present in the source texture before the DOF gather operation.
                if dof_enabled:
                    coc = np.abs(depth - focus_distance) / np.maximum(depth, 0.05)
                    radius_pixels = np.clip(
                        coc * float(CAMERA_APERTURE_RADIUS) * min(width, height) * 0.25,
                        0.0,
                        20.0,
                    )
                    active = (depth > 0.0) & (radius_pixels >= 0.35)
                    if np.any(active):
                        color_sum = color * 1.35
                        weight_sum = np.full(depth.shape, 1.35, dtype=np.float32)
                        for sample_index in range(sample_count):
                            disk_radius = math.sqrt((sample_index + 0.5) / sample_count)
                            angle = sample_index * 2.399963229728653
                            lens_offset_x = math.cos(angle) * disk_radius * radius_pixels
                            lens_offset_y = math.sin(angle) * disk_radius * radius_pixels
                            sample = _sample_camera_filtered_scene(
                                frame, x_line + lens_offset_x, y_line - lens_offset_y, width, height,
                            )
                            depth_delta = np.abs(sample[..., 3] - depth)
                            depth_weight = np.exp(-depth_delta / np.maximum(0.025 * depth, 0.02))
                            radial_weight = 1.0 - 0.25 * np.sqrt(lens_offset_x * lens_offset_x + lens_offset_y * lens_offset_y) / np.maximum(radius_pixels, 1.0)
                            weight = np.maximum(depth_weight * radial_weight, 0.015) * active
                            color_sum += sample[..., :3] * weight[..., None]
                            weight_sum += weight
                        color = np.where(
                            active[..., None],
                            color_sum / np.maximum(weight_sum[..., None], 1e-5),
                            color,
                        )

                # The post shader samples red/blue from the color-graded scene
                # texture, while green retains the depth-of-field result.
                if chromatic_strength > 1e-8:
                    radial_x = x_line + 0.5 - width * 0.5
                    radial_y = y_line + 0.5 - height * 0.5
                    radial_length = np.sqrt(radial_x * radial_x + radial_y * radial_y)
                    shift_length = chromatic_strength * min(width, height)
                    shift_x = np.where(
                        radial_length > 1e-6,
                        radial_x / np.maximum(radial_length, 1e-6) * shift_length,
                        0.0,
                    )
                    shift_y = np.where(
                        radial_length > 1e-6,
                        radial_y / np.maximum(radial_length, 1e-6) * shift_length,
                        0.0,
                    )
                    red = _sample_camera_filtered_scene(
                        frame, x_line + shift_x, y_line + shift_y, width, height,
                    )[..., 0]
                    blue = _sample_camera_filtered_scene(
                        frame, x_line - shift_x, y_line - shift_y, width, height,
                    )[..., 2]
                    color = np.stack((red, color[..., 1], blue), axis=-1)

                rgb8 = np.clip(color * 255.0 + 0.5, 0.0, 255.0).astype(np.uint8)
                left_padding = b"\x00" * (offset_x * 3)
                right_padding = b"\x00" * ((canvas_width - offset_x - width) * 3)
                for row in rgb8:
                    emit_compressed(b"\x00" + left_padding + row.tobytes() + right_padding)
                if settings_window is not None:
                    settings_window.update()
                    if settings_window.export_cancel_requested:
                        settings_window.export_cancel_requested = False
                        raise ExportCancelled("Export cancelled during camera post-processing.")

            for _ in range(canvas_height - offset_y - height):
                emit_compressed(black_scanline)

            idat_buffer.extend(compressor.flush())
            if idat_buffer:
                write_png_chunk(output, b"IDAT", bytes(idat_buffer))
            write_png_chunk(output, b"IEND", b"")
        os.replace(temporary_png, filename)
    except Exception:
        try:
            Path(filename).with_name(Path(filename).name + ".partial").unlink(missing_ok=True)
        except OSError:
            pass
        raise
    finally:
        if frame is not None:
            del frame
        try:
            raw_path.unlink(missing_ok=True)
        except OSError:
            pass

def _cleanup_screenshot_tiles(tile_directory):
    """Remove temporary tile arrays and assembly buffers after success or failure."""
    tile_directory = Path(tile_directory)
    for tile_path in tile_directory.glob("tile_*.npy"):
        try:
            tile_path.unlink()
        except OSError:
            pass
    for temporary_name in ("assembled_rgba.f16",):
        try:
            (tile_directory / temporary_name).unlink(missing_ok=True)
        except OSError:
            pass
    try:
        tile_directory.rmdir()
    except OSError:
        pass


def _json_safe(value):
    """Convert NumPy and nested Python values into JSON-safe primitives."""
    if isinstance(value, np.ndarray):
        return value.tolist()
    if isinstance(value, np.integer):
        return int(value)
    if isinstance(value, np.floating):
        return float(value)
    if isinstance(value, dict):
        return {str(key): _json_safe(item) for key, item in value.items()}
    if isinstance(value, (list, tuple)):
        return [_json_safe(item) for item in value]
    if isinstance(value, (str, int, float, bool)) or value is None:
        return value
    return str(value)


def screenshot_layout(window_size, explicit_size=None, relative_enabled=None, relative_scale=None):
    """Return the FULL output canvas as the render region (never letterbox it).

    For explicit/non-relative exports, the original window framing is represented
    by a virtual centered rectangle, but the area outside that rectangle is
    rendered by expanding the camera frustum. Keeping the returned render region
    equal to the canvas prevents black top/bottom or side bands.
    """
    window_width, window_height = max(1, int(window_size[0])), max(1, int(window_size[1]))
    use_relative = SCREENSHOT_RELATIVE_RESOLUTION_ENABLED if relative_enabled is None else bool(relative_enabled)
    scale = float(SCREENSHOT_RELATIVE_SCALE if relative_scale is None else relative_scale)
    if not math.isfinite(scale) or not 0.25 <= scale <= 16.0:
        raise ValueError("Relative screenshot scale must be between 0.25 and 16.")
    if use_relative:
        # Clamp uniformly; never distort the requested live-window aspect ratio.
        effective_scale = min(scale, 30000.0 / max(window_width, window_height))
        output_width = max(1, int(round(window_width * effective_scale)))
        output_height = max(1, int(round(window_height * effective_scale)))
    else:
        output_width, output_height = explicit_size or (SCREENSHOT_WIDTH, SCREENSHOT_HEIGHT)
        output_width, output_height = int(output_width), int(output_height)
        if not (320 <= output_width <= 30000 and 240 <= output_height <= 30000):
            raise ValueError("Explicit screenshot dimensions are outside the supported 320..30000 by 240..30000 range.")
    return output_width, output_height, output_width, output_height, 0, 0


def screenshot_framing(window_size, output_size):
    """Return the centered live-window rectangle and ray expansion multiplier.

    The rectangle identifies the part of the expanded image having the same
    angular framing as the interactive window. Everything outside it is rendered
    as additional camera view, not filled with padding.
    """
    window_width, window_height = max(1, int(window_size[0])), max(1, int(window_size[1]))
    output_width, output_height = max(1, int(output_size[0])), max(1, int(output_size[1]))
    fit = min(output_width / window_width, output_height / window_height)
    view_width = max(1, min(output_width, int(round(window_width * fit))))
    view_height = max(1, min(output_height, int(round(window_height * fit))))
    offset_x = (output_width - view_width) // 2
    offset_y = (output_height - view_height) // 2
    # Scale screen coordinates from the live view height to the full output
    # height. This preserves the exact central-window ray field and extends it.
    frame_scale = output_height / max(window_height * fit, 1e-9)
    return (offset_x, offset_y, view_width, view_height), float(frame_scale)


def save_high_resolution_screenshot(
    program,
    vao,
    locations,
    camera,
    camera_rotation,
    light_position,
    settings_window=None,
    gbuffer_pipeline=None,
    move_speed=MOVE_SPEED,
):
    """Render the expanded full output view in tiles, then apply global camera effects."""

    window_width, window_height = pygame.display.get_window_size()
    output_width, output_height, width, height, offset_x, offset_y = screenshot_layout(
        (window_width, window_height), (SCREENSHOT_WIDTH, SCREENSHOT_HEIGHT),
    )
    live_view_rectangle, screenshot_frame_scale = screenshot_framing(
        (window_width, window_height), (output_width, output_height),
    )
    tile_size = SCREENSHOT_TILE_SIZE
    effective_screenshot_steps = (
        SCREENSHOT_MAX_STEPS if OBJECT_MODE == "Fractal" else GEOMETRY_RENDER_STEP_BUDGET
    )

    # Render AA screenshots at twice the output resolution, then downsample
    # each tile. This keeps every subpixel sample on one global pixel grid and
    # avoids seams/repeating patterns from shader-level offsets in tile-local
    # fragment coordinates. The saved image remains width x height.
    render_scale = 2 if ANTI_ALIASING else 1
    render_tile_size = tile_size * render_scale

    SCREENSHOT_DIRECTORY.mkdir(parents=True, exist_ok=True)

    timestamp = datetime.now().strftime("%Y%m%d_%H%M%S")

    filename = SCREENSHOT_DIRECTORY / (
        f"fractal_{output_width}x{output_height}_{timestamp}.png"
    )

    tile_directory = SCREENSHOT_TILE_DIRECTORY / timestamp
    tile_directory.mkdir(parents=True, exist_ok=True)

    columns = math.ceil(width / tile_size)
    rows = math.ceil(height / tile_size)
    total_tiles = columns * rows
    completed_tiles = 0
    gbuffer_export_usable = True
    if settings_window is not None:
        settings_window.export_in_progress = True
        settings_window.export_cancel_requested = False

    screenshot_settings = get_settings_snapshot()
    screenshot_settings["WIDTH"] = int(window_width)
    screenshot_settings["HEIGHT"] = int(window_height)
    metadata = _json_safe({
        "application": "MandelJulia",
        "version": __version__,
        "created_at": datetime.now().astimezone().isoformat(timespec="seconds"),
        "output_size": [output_width, output_height],
        "render_view_size": [width, height],
        "view_rectangle": list(live_view_rectangle),
        "window_size": [window_width, window_height],
        "screenshot_ray_frame_scale": float(screenshot_frame_scale),
        "expanded_view_rendered": True,
        "relative_resolution": bool(SCREENSHOT_RELATIVE_RESOLUTION_ENABLED),
        "relative_scale": float(SCREENSHOT_RELATIVE_SCALE),
        "camera_position": np.asarray(camera, dtype=float).tolist(),
        "camera_rotation": np.asarray(camera_rotation, dtype=float).tolist(),
        "forward_vector": camera_forward(camera_rotation).astype(float).tolist(),
        "light_position": np.asarray(light_position, dtype=float).tolist(),
        "move_speed": float(move_speed),
        "settings": screenshot_settings,
    })

    framebuffer = glGenFramebuffers(1)
    texture = glGenTextures(1)

    try:
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer)
        glBindTexture(GL_TEXTURE_2D, texture)

        glTexParameteri(
            GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST
        )
        glTexParameteri(
            GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST
        )
        glTexParameteri(
            GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE
        )
        glTexParameteri(
            GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE
        )
        # Reuse one texture for every tile. With AA enabled it stores a tile
        # at 2x resolution before CPU-side downsampling to the final tile size.
        glTexImage2D(
            GL_TEXTURE_2D,
            0,
            0x881A,  # GL_RGBA16F: preserve HDR color and floating-point hit depth.
            render_tile_size,
            render_tile_size,
            0,
            GL_RGBA,
            GL_FLOAT,
            None,
        )

        glFramebufferTexture2D(
            GL_FRAMEBUFFER,
            GL_COLOR_ATTACHMENT0,
            GL_TEXTURE_2D,
            texture,
            0,
        )

        glDrawBuffer(GL_COLOR_ATTACHMENT0)
        glReadBuffer(GL_COLOR_ATTACHMENT0)
        if glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE:
            raise RuntimeError("Incomplete framebuffer for screenshot tiles.")

        glUseProgram(program)
        set_camera_effects_neutral(locations)

        glUniform1i(
            locations["uMaxIteration"], int(SCREENSHOT_ITERATIONS)
        )
        glUniform1i(
            locations["uMaxSteps"], int(effective_screenshot_steps)
        )
        glUniform1f(
            locations["uStepSize"], float(SCREENSHOT_STEP_SIZE)
        )
        glUniform1i(
            locations["uShadowSteps"],
            SCREENSHOT_SHADOW_STEPS,
        )
        glUniform1f(locations["uPreviewStepScale"], 1.0)
        glUniform1f(locations["uPreviewLengthScale"], 1.0)

        # The tiled screenshot uses true 2x raster supersampling when enabled.
        # Disable the shader's four-sample wrapper to avoid accidentally doing
        # 4x4 samples per output pixel (and to keep sample placement global).
        glUniform1i(locations["uAntiAliasing"], 0)
        # Zoom/projection alter ray generation, so apply them before the tiled
        # scene render. Saturation/exposure/tone mapping remain in the global
        # post-assembly image pass below.
        if locations.get("uCameraZoom", -1) >= 0:
            glUniform1f(locations["uCameraZoom"], float(CAMERA_ZOOM))
        if locations.get("uFov", -1) >= 0:
            glUniform1f(locations["uFov"], float(FOV))
        if locations.get("uProjectionMode", -1) >= 0:
            glUniform1i(locations["uProjectionMode"], int(PROJECTION_MODE_IDS.get(PROJECTION_MODE, 0)))
        if locations.get("uProjectionMorph", -1) >= 0:
            glUniform1f(locations["uProjectionMorph"], float(PROJECTION_MORPH))
        glUniform2f(
            locations["uResolution"],
            float(width * render_scale),
            float(height * render_scale),
        )
        glUniform4fv(locations["uCameraPosition"], 1, camera)
        glUniformMatrix4fv(
            locations["uRotation"],
            1,
            GL_FALSE,
            np.ascontiguousarray(camera_rotation.T),
        )
        glUniform4fv(locations["uLightPosition"], 1, light_position)

        glBindVertexArray(vao)

        # Store and assemble rows in top-to-bottom order, while OpenGL's global
        # raster coordinate is bottom-to-top. The final (short) row can be any
        # height; its origin is computed from the actual tile extent, not by an
        # integer-divided height difference.
        for tile_row_from_top in range(rows):
            top_y = tile_row_from_top * tile_size
            tile_height = min(tile_size, height - top_y)
            gl_y = height - top_y - tile_height
            render_height = tile_height * render_scale

            for x in range(0, width, tile_size):
                if settings_window is not None:
                    settings_window.update()
                    if settings_window.export_cancel_requested:
                        settings_window.export_cancel_requested = False
                        raise ExportCancelled("Export cancelled by user between tiles.")
                    settings_window.status.set(f"Rendering export: tile {completed_tiles + 1}/{total_tiles} ({100 * completed_tiles / total_tiles:.1f}%)")
                pygame.event.pump()
                tile_width = min(tile_size, width - x)
                render_width = tile_width * render_scale

                # Origins and full resolution are both scaled into the same
                # 2x coordinate space; neighboring tiles therefore meet on
                # exactly the same global subpixel grid.
                tile_origin = (float(x * render_scale), float(gl_y * render_scale))
                # The previous multipass tile unbinds its program/VAO. Rebind the
                # scene program before touching scene uniforms for every tile.
                glUseProgram(program)
                glUniform2f(locations["uResolution"], float(width * render_scale), float(height * render_scale))
                glUniform1f(locations["uCameraZoom"], float(CAMERA_ZOOM))
                if locations.get("uScreenshotFrameScale", -1) >= 0:
                    glUniform1f(locations["uScreenshotFrameScale"], float(screenshot_frame_scale))
                glUniform2f(locations["uTileOrigin"], *tile_origin)

                screenshot_fractal_de_optics = bool(
                    OBJECT_MODE == "Fractal" and DISTANCE_ESTIMATION_ENABLED
                    and MATERIAL_MODE == "Glass"
                )
                screenshot_multi_true_optics = bool(
                    OBJECT_MODE == "Multi-Object Scene" and MULTI_BOUNCE_ENABLED
                    and gbuffer_pipeline is not None
                    and gbuffer_pipeline._active_optical_paths()[0]
                )
                use_gbuffer_tile = bool(
                    GBUFFER_MULTIPASS_ENABLED and gbuffer_pipeline is not None
                    and getattr(gbuffer_pipeline, "enabled", True)
                    and gbuffer_export_usable and not screenshot_fractal_de_optics
                    and not screenshot_multi_true_optics
                )
                if use_gbuffer_tile:
                    try:
                        gbuffer_pipeline.render(
                            program, vao, locations, camera, camera_rotation, light_position,
                            render_width, render_height,
                            camera_postprocess=None, use_dof=False,
                            target_framebuffer=framebuffer,
                            full_resolution=(width * render_scale, height * render_scale),
                            tile_origin=tile_origin,
                            pixel_scale=min(width * render_scale, height * render_scale),
                            variant=select_shader_variant(OBJECT_MODE, MATERIAL_MODE, MULTI_BOUNCE_ENABLED),
                            defer_camera_effects=True,
                            ray_frame_scale=screenshot_frame_scale,
                        )
                    except Exception as error:
                        print(f"G-buffer screenshot pass failed; using the forward renderer for the remaining tiles: {error}", flush=True)
                        gbuffer_export_usable = False
                        use_gbuffer_tile = False
                if not use_gbuffer_tile:
                    fallback_variant = select_shader_variant(OBJECT_MODE, MATERIAL_MODE, MULTI_BOUNCE_ENABLED)
                    fallback_program, fallback_locations = get_forward_fallback_program(
                        fallback_variant, locations.keys()
                    )
                    glUseProgram(fallback_program)
                    set_fixed_uniforms(fallback_locations)
                    set_camera_effects_neutral(fallback_locations)
                    glUniform1i(fallback_locations["uMaxIteration"], int(SCREENSHOT_ITERATIONS))
                    glUniform1i(fallback_locations["uMaxSteps"], int(effective_screenshot_steps))
                    glUniform1f(fallback_locations["uStepSize"], float(SCREENSHOT_STEP_SIZE))
                    glUniform1i(fallback_locations["uShadowSteps"], int(SCREENSHOT_SHADOW_STEPS))
                    glUniform1f(fallback_locations["uPreviewStepScale"], 1.0)
                    glUniform1f(fallback_locations["uPreviewLengthScale"], 1.0)
                    glUniform1i(fallback_locations["uAntiAliasing"], 0)
                    # The forward ray generator uses uResolution as the FULL
                    # screenshot view dimensions; gl_FragCoord is tile-local and
                    # uTileOrigin supplies its global pixel offset.
                    glUniform2f(fallback_locations["uResolution"], float(width * render_scale), float(height * render_scale))
                    if fallback_locations.get("uCameraZoom", -1) >= 0:
                        glUniform1f(fallback_locations["uCameraZoom"], float(CAMERA_ZOOM))
                    if fallback_locations.get("uScreenshotFrameScale", -1) >= 0:
                        glUniform1f(fallback_locations["uScreenshotFrameScale"], float(screenshot_frame_scale))
                    if fallback_locations.get("uFov", -1) >= 0:
                        glUniform1f(fallback_locations["uFov"], float(FOV))
                    if fallback_locations.get("uProjectionMode", -1) >= 0:
                        glUniform1i(fallback_locations["uProjectionMode"], int(PROJECTION_MODE_IDS.get(PROJECTION_MODE, 0)))
                    if fallback_locations.get("uProjectionMorph", -1) >= 0:
                        glUniform1f(fallback_locations["uProjectionMorph"], float(PROJECTION_MORPH))
                    glUniform2f(fallback_locations["uTileOrigin"], *tile_origin)
                    glUniform4fv(fallback_locations["uCameraPosition"], 1, camera)
                    glUniformMatrix4fv(fallback_locations["uRotation"], 1, GL_FALSE,
                                       np.ascontiguousarray(camera_rotation.T))
                    glUniform4fv(fallback_locations["uLightPosition"], 1, light_position)
                    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer)
                    glViewport(0, 0, render_width, render_height)
                    glClear(GL_COLOR_BUFFER_BIT)
                    glBindVertexArray(vao)
                    glDrawArrays(GL_TRIANGLES, 0, 6)

                glBindFramebuffer(GL_FRAMEBUFFER, framebuffer)
                glReadBuffer(GL_COLOR_ATTACHMENT0)
                pixels = glReadPixels(
                    0, 0, render_width, render_height, GL_RGBA, GL_FLOAT,
                )
                tile = np.frombuffer(pixels, dtype=np.float32).reshape(
                    render_height, render_width, 4
                )[::-1].copy()  # OpenGL bottom-up -> image top-down.
                if render_scale > 1:
                    tile = tile.reshape(tile_height, render_scale, tile_width, render_scale, 4).mean(axis=(1, 3))
                tile_column = x // tile_size
                tile_row = tile_row_from_top
                tile_path = tile_directory / f"tile_{tile_column}_{tile_row}.npy"
                try:
                    np.save(tile_path, tile.astype(np.float16, copy=False), allow_pickle=False)
                finally:
                    del pixels, tile

                completed_tiles += 1

                print(
                    f"\rRendering tiles: {completed_tiles}/{total_tiles} "
                    f"({100 * completed_tiles / total_tiles:.1f}%)",
                    end="",
                    flush=True,
                )

        print("\nRendering complete. Assembling final PNG...")

        if settings_window is not None:
            settings_window.status.set("Assembling screenshot; applying camera filters to the completed image...")
        assemble_and_postprocess_float_tiles(
            tile_directory, filename, width, height, tile_size, columns,
            settings_window=settings_window,
            canvas_width=output_width, canvas_height=output_height,
            offset_x=offset_x, offset_y=offset_y, metadata=metadata,
        )
        sidecar = filename.with_suffix(".json")
        temporary_sidecar = sidecar.with_suffix(".json.partial")
        temporary_sidecar.write_text(json.dumps(metadata, indent=2, ensure_ascii=False), encoding="utf-8")
        os.replace(temporary_sidecar, sidecar)

        # Remove temporary float tiles only after successful assembly and filtering.
        _cleanup_screenshot_tiles(tile_directory)

        print(f"Screenshot saved: {filename.resolve()}")
        print(f"Screenshot metadata saved: {sidecar.resolve()}")
        if settings_window is not None:
            settings_window.status.set(f"Export complete: {filename} (view metadata saved alongside)")

    except ExportCancelled:
        _cleanup_screenshot_tiles(tile_directory)
        print("\nHigh-resolution export cancelled by user.")
        if settings_window is not None:
            settings_window.status.set("Export cancelled. Partial tiles removed.")
        raise
    except Exception:
        _cleanup_screenshot_tiles(tile_directory)
        raise
    finally:
        if settings_window is not None:
            settings_window.export_in_progress = False
        glBindVertexArray(0)
        glBindFramebuffer(GL_FRAMEBUFFER, 0)

        glDeleteTextures([texture])
        glDeleteFramebuffers(1, [framebuffer])

        # Restore normal interactive rendering settings.
        glUseProgram(program)
        upload_camera_shader_uniforms(locations)

        glUniform1i(
            locations["uMaxIteration"], int(MAX_ITERATION)
        )
        glUniform1i(
            locations["uMaxSteps"], int(MAX_STEPS if OBJECT_MODE == "Fractal" else GEOMETRY_RENDER_STEP_BUDGET)
        )
        glUniform1f(
            locations["uStepSize"], float(STEP_SIZE)
        )
        glUniform1i(
            locations["uShadowSteps"],
            SHADOW_STEPS,
        )
        # Restore the interactive shader-level antialiasing setting and safe ray range.
        glUniform1i(locations["uAntiAliasing"], int(ANTI_ALIASING))
        glUniform1f(locations["uPreviewStepScale"], 1.0)
        glUniform1f(locations["uPreviewLengthScale"], 1.0)

        window_width, window_height = pygame.display.get_window_size()
        window_width = max(window_width, 1)
        window_height = max(window_height, 1)
        if gbuffer_pipeline is not None:
            try:
                gbuffer_pipeline.enabled = True
                gbuffer_pipeline.ensure_size(window_width, window_height)
                gbuffer_pipeline.history_count = 0
                gbuffer_pipeline.history_signature = None
                gbuffer_pipeline.temporal_frame_index = 0
            except Exception as restore_error:
                # Keep the renderer usable via the forward path if the driver
                # cannot recreate an optional deferred target after an export.
                gbuffer_pipeline.enabled = False
                print(f"Could not restore G-buffer targets after screenshot: {restore_error}", flush=True)

        glUniform2f(
            locations["uResolution"],
            float(window_width),
            float(window_height),
        )
        glUniform2f(locations["uTileOrigin"], 0.0, 0.0)

        glViewport(0, 0, window_width, window_height)

class ExportCancelled(RuntimeError):
    """Raised when the user cancels tiled export between completed tiles."""


def benchmark_shading_paths(program, vao, locations, camera, rotation, light, repetitions=4):
    """Time GPU render submissions for normal/shadow variants (approximate benchmark)."""
    glUseProgram(program)
    width, height = pygame.display.get_window_size()
    width, height = max(320, min(width, 960)), max(240, min(height, 720))
    upload_frame_uniforms(locations, camera, rotation, light, width, height)
    glViewport(0, 0, width, height)
    glBindVertexArray(vao)
    results = []
    was_distance_estimation_enabled = int(DISTANCE_ESTIMATION_ENABLED)
    glUniform1i(locations["uDistanceEstimationEnabled"], 0)
    variants = (("Normals + shadows", 1, 1), ("Normals, shadows off", 1, 0), ("Fast normal, shadows off", 0, 0))
    try:
        for label, use_normals, use_shadows in variants:
            glUniform1i(locations["uEnableNormalEstimation"], use_normals)
            glUniform1i(locations["uEnableShadows"], use_shadows)
            glFinish()
            started = time.perf_counter()
            for _ in range(repetitions):
                glClear(GL_COLOR_BUFFER_BIT)
                glDrawArrays(GL_TRIANGLES, 0, 6)
            glFinish()
            elapsed_ms = (time.perf_counter() - started) * 1000.0 / repetitions
            results.append(f"{label}: {elapsed_ms:.1f} ms/frame")
    finally:
        glUniform1i(locations["uEnableNormalEstimation"], 1)
        glUniform1i(locations["uEnableShadows"], 1)
        glUniform1i(locations["uDistanceEstimationEnabled"], was_distance_estimation_enabled)
        glBindVertexArray(0)
    print("Shading benchmark (GPU-synchronized wall time): " + " | ".join(results))
    return results


# =============================================================================
# 10. Application lifecycle
# =============================================================================

def _tk_toplevel_has_focus(widget) -> bool:
    """Check Tk focus without mapping the focus path back to a Python widget.

    ttk widgets can create transient children (notably Combobox ``popdown``)
    that are valid to Tk but absent from tkinter's ``children`` dictionary.
    ``Widget.focus_displayof()`` calls ``_nametowidget`` and can therefore
    raise KeyError for those paths. Query Tcl directly and compare top-level
    window paths instead.
    """
    try:
        if not widget.winfo_exists():
            return False
        focus_path = widget.tk.call("focus", "-displayof", widget._w)
        if not focus_path:
            return False
        focused_toplevel = widget.tk.call("winfo", "toplevel", focus_path)
        own_toplevel = widget.tk.call("winfo", "toplevel", widget._w)
        return str(focused_toplevel) == str(own_toplevel)
    except (tk.TclError, AttributeError, KeyError, TypeError):
        # A Tk window can be destroyed while focus is being checked. Treat that
        # as unfocused; importantly, never let a transient popdown crash the loop.
        return False


def application_has_focus(settings_window=None) -> bool:
    """Return true when either the renderer or its settings window is focused."""
    try:
        if pygame.key.get_focused():
            return True
    except Exception:
        pass

    if settings_window is not None:
        try:
            if settings_window.window.state() != "withdrawn":
                if _tk_toplevel_has_focus(settings_window.window):
                    return True
        except (tk.TclError, AttributeError, KeyError):
            # Tk can temporarily lose a window between state and focus queries.
            pass

        try:
            if _tk_toplevel_has_focus(settings_window.root):
                return True
        except (tk.TclError, AttributeError, KeyError):
            pass
    return False


def resize_renderer_window(width: int, height: int) -> None:
    """Resize the existing SDL2/OpenGL window without recreating its context."""
    from pygame._sdl2.video import Window
    live_window = Window.from_display_module()
    live_window.size = (max(320, int(width)), max(240, int(height)))


def build_executable_if_requested() -> bool:
    """Build a standalone exe once when the source-level switch is enabled.

    Returns true when packaging was requested and the caller should exit after
    the build; the resulting executable still compiles GLSL for the local GPU.
    """
    if not BUILD_EXE_ON_STARTUP or getattr(sys, "frozen", False):
        return False
    script_path = Path(__file__).resolve()
    command = [
        sys.executable, "-m", "PyInstaller", "--onefile", "--windowed", "--clean",
        "--name", "MandelJuliaV2_8_8_Enhanced", "--collect-all", "pygame",
        "--collect-all", "OpenGL", "--collect-all", "PIL", str(script_path),
    ]
    print("Building a standalone executable with PyInstaller...")
    try:
        result = subprocess.run(command, cwd=str(script_path.parent), check=False)
    except OSError as error:
        raise RuntimeError(f"Could not run PyInstaller: {error}. Install it with '{sys.executable} -m pip install pyinstaller'.") from error
    if result.returncode != 0:
        raise RuntimeError(
            f"PyInstaller returned exit code {result.returncode}. Install/repair PyInstaller, then retry with BUILD_EXE_ON_STARTUP = True."
        )
    print(f"Executable created under: {script_path.parent / 'dist' / 'MandelJuliaV2_8_8_Enhanced.exe'}")
    return True


def configure_glsl_version_for_context(version_text: str):
    """Use the newest GLSL core language version supported by the created context."""
    global VERTEX_SHADER, FRAGMENT_SHADER, CAMERA_POST_FRAGMENT_SHADER
    import re
    match = re.search(r"(\d+)\.(\d+)", version_text or "")
    if not match:
        print("Could not parse OpenGL version; retaining GLSL 330 core.")
        return 330
    major, minor = int(match.group(1)), int(match.group(2))
    glsl_version = major * 100 + minor * 10
    glsl_version = max(330, min(460, glsl_version))
    VERTEX_SHADER = re.sub(r"^#version\s+\d+\s+core", f"#version {glsl_version} core", VERTEX_SHADER, count=1)
    FRAGMENT_SHADER = re.sub(r"^#version\s+\d+\s+core", f"#version {glsl_version} core", FRAGMENT_SHADER, count=1)
    CAMERA_POST_FRAGMENT_SHADER = re.sub(r"^#version\s+\d+\s+core", f"#version {glsl_version} core", CAMERA_POST_FRAGMENT_SHADER, count=1)
    print(f"GLSL language selected: {glsl_version}")
    return glsl_version


def create_highest_supported_gl_context(size):
    """Try OpenGL 4.6 down to the application's GLSL 3.30 minimum."""
    attempts = []
    for major, minor in ((4, 6), (4, 5), (4, 4), (4, 3), (4, 2), (4, 1), (4, 0), (3, 3)):
        try:
            pygame.display.gl_set_attribute(pygame.GL_CONTEXT_MAJOR_VERSION, major)
            pygame.display.gl_set_attribute(pygame.GL_CONTEXT_MINOR_VERSION, minor)
            pygame.display.gl_set_attribute(pygame.GL_CONTEXT_PROFILE_MASK, pygame.GL_CONTEXT_PROFILE_CORE)
            pygame.display.set_mode(size, DOUBLEBUF | OPENGL | pygame.RESIZABLE)
            version = glGetString(GL_VERSION)
            version_text = version.decode("ascii", "replace") if isinstance(version, bytes) else str(version or "unknown")
            print(f"OpenGL context requested {major}.{minor}; driver supplied {version_text}")
            return version_text
        except Exception as error:
            attempts.append(f"{major}.{minor}: {error}")
            try:
                pygame.display.quit()
                pygame.display.init()
            except Exception:
                pass
    raise RuntimeError("Could not create an OpenGL 3.3+ core context. Attempts: " + " | ".join(attempts))


def main():
    # These values are module-level settings updated by the settings UI.
    # OBJECT_MODE is also restored in the shader-failure fallback below, so it
    # must be declared global before its first read during startup.
    global MULTI_BOUNCE_ENABLED, OBJECT_MODE, WIDTH, HEIGHT, FLOOR_MATERIAL_MODE
    pygame.init()

    program = None
    vao = None
    vbo = None
    settings = None
    compile_splash = None
    camera_postprocess = None
    gbuffer_pipeline = None
    shader_programs = {}
    shader_locations = {}
    shader_build_errors = {}
    active_shader_variant = "default"
    pending_shader_build = None
    parallel_shader_compile = False
    requested_window_size = (WIDTH, HEIGHT)
    last_move_speed_setting = MOVE_SPEED

    try:
        version_text = create_highest_supported_gl_context((WIDTH, HEIGHT))
        configure_glsl_version_for_context(version_text)
        pygame.display.set_caption(WINDOW_TITLE)
        print("OpenGL selected:", version_text)
        for label, enum in (("Vendor", getattr(_gl, "GL_VENDOR", 0x1F00)),
                            ("Renderer", getattr(_gl, "GL_RENDERER", 0x1F01)),
                            ("GLSL driver version", getattr(_gl, "GL_SHADING_LANGUAGE_VERSION", 0x8B8C))):
            try:
                value = glGetString(enum)
                print(f"GPU {label}:", value.decode("utf-8", "replace") if isinstance(value, bytes) else value)
            except Exception:
                pass
        parallel_shader_compile = supports_parallel_shader_compile()
        if parallel_shader_compile:
            configure_parallel_shader_compiler()
        print("Parallel shader compile:", "available" if parallel_shader_compile else "unavailable (driver will compile synchronously)")
        print("Program binary cache API:", "available" if _program_binary_api_available() else "unavailable")
        print("Shader architecture: dependency-compiled standalone scene-family GLSL (reachable functions only; no inactive-family stubs) + primary G-buffer/deferred lighting + DE-aware fractal reflections + screen-space optics elsewhere + Jacobian reuse + progressive temporal AA + independent camera DOF")

        # Show the current compile/link stage during startup. OpenGL does not
        # expose a portable percentage for synchronous compilation, so this is
        # an honest stage indicator, not a fabricated numeric progress value.
        compile_splash = ShaderCompileSplash()
        if RUN_SHADER_VARIANT_BENCHMARK or RUN_SHADER_COMPONENT_ABLATION_BENCHMARK:
            try:
                if RUN_SHADER_VARIANT_BENCHMARK:
                    benchmark_shader_variants(compile_splash.update, force_relink=True)
                if RUN_SHADER_COMPONENT_ABLATION_BENCHMARK:
                    benchmark_shader_component_ablations(
                        SHADER_ABLATION_BENCHMARK_VARIANT,
                        components=SHADER_ABLATION_COMPONENTS_TO_TEST,
                        progress_callback=compile_splash.update,
                    )
            finally:
                compile_splash.close()
                compile_splash = None
            print(f"Benchmark log: {SHADER_BUILD_LOG_PATH}")
            print("Disable the shader benchmark flags and restart for normal rendering.")
            return
        startup_variant = select_shader_variant(OBJECT_MODE, MATERIAL_MODE, MULTI_BOUNCE_ENABLED)
        try:
            if parallel_shader_compile:
                compile_splash.update(f"Submitting {startup_variant.replace('_', ' ')} scene-family shader to the GPU driver…")
                startup_job = begin_parallel_shader_program(startup_variant, "gbuffer" if GBUFFER_MULTIPASS_ENABLED else "forward")
                try:
                    while True:
                        stage = startup_job.get("stage", "compile")
                        if stage == "cached":
                            message = "Loading persistent shader binary…"
                        elif stage == "compile":
                            message = "Compiling vertex and fragment shaders in the GPU driver…"
                        else:
                            message = "Linking shader program…"
                        compile_splash.update(message)
                        pygame.event.pump()
                        finished = poll_parallel_shader_program(startup_job)
                        if finished is not None:
                            program = finished
                            break
                        time.sleep(0.02)
                    shader_programs[startup_variant] = program
                    shader_programs["default"] = program
                    compile_splash.update(f"{startup_variant.replace('_', ' ')} shader loaded; preparing renderer…")
                except Exception:
                    release_parallel_shader_job(startup_job)
                    raise
            else:
                # Without GL_KHR/ARB_parallel_shader_compile, the driver can block
                # inside compile/link calls. Show the stage before each call rather
                # than displaying a misleading numerical percentage.
                program = create_shader_program(startup_variant, compile_splash.update, pass_kind="gbuffer" if GBUFFER_MULTIPASS_ENABLED else "forward")
                shader_programs[startup_variant] = program
                shader_programs["default"] = program
        finally:
            compile_splash.close()
            compile_splash = None
        vao, vbo = create_fullscreen_quad()
        camera_postprocess = CameraPostProcessPipeline()
        if GBUFFER_MULTIPASS_ENABLED:
            try:
                gbuffer_pipeline = GBufferMultipassPipeline()
            except Exception as gbuffer_error:
                print(f"G-buffer pipeline unavailable; retaining the forward renderer: {gbuffer_error}", flush=True)
                gbuffer_pipeline = None

        uniform_names = list(FIXED_UNIFORMS) + [
            "uResolution",
            "uGBufferPass", "uMovementProbeEnabled", "uMovementProbeDirection", "uCameraZoom",
            "uProjectionMode",
            "uProjectionMorph",
            "uDepthOfFieldEnabled", "uFocusDistance", "uApertureRadius", "uDofSamples",
            "uLensDistortion", "uLensVignette", "uChromaticAberration", "uExposureEV",
            "uCameraContrast", "uCameraSaturation", "uToneMapping",
            "uCameraPosition",
            "uRotation",
            "uLightPosition",
            "uTileOrigin", "uTemporalJitter", "uScreenshotFrameScale",
            "uColorMode", "uEscapeThresholdMode", "uFractalType", "uQuaternionZ0", "uQuaternionC", "uPaletteStyle", "uPalettePoint", "uGhostPaletteStyle",
            "uUserSphereEnabled", "uUserSphereColor", "uUserSphereRadius", "uUserSphereDistance",
            "uDividerEnabled", "uDividerPoint", "uDividerNormal", "uDividerKeepPositive",
            "uMonoColor",
            "uAntiAliasing",
            "uMetallicEnabled",
            "uMetallicReflectionStrength",
            "uMetallicGlossiness",
            "uMaterialMode", "uMaterialRoughness", "uMaterialIor", "uMaterialTransmission",
            "uGlassPathSteps", "uGlassIterationCap", "uMultiBounceEnabled", "uMaxOpticalBounces",
            "uSmoothEscapeColoring", "uSmoothColorScale", "uDistanceEstimationEnabled", "uParameterOffset",
            "uObjectMode", "uComplexGraphColorMode", "uSceneAxisDisplay", "uComplexGraphInputLines", "uComplexGraphLineDetail", "uGhostOverlayEnabled", "uGhostOverlayStrength", "uGhostOverlayAngle", "uGhostOverlayRayCount", "uSurfaceGlow", "uEnableShadows", "uEnableNormalEstimation",
            "uSceneObjectCount", "uSceneObjectPositions[0]", "uSceneObjectMeta[0]", "uSceneObjectMaterial[0]", "uSceneObjectTintStrength[0]", "uSceneClipRadius",
            "uFloorEnabled", "uFloorHeight", "uFloorColor", "uFloorMaterialMode", "uFloorRoughness", "uFloorReflectionStrength", "uFloorShadowsEnabled",
            "uPreviewStepScale", "uPreviewLengthScale",
        ]

        locations = get_uniform_locations(
            program,
            uniform_names,
            strict=False,
        )
        shader_locations["default"] = locations
        shader_locations[startup_variant] = locations
        active_shader_variant = startup_variant

        glUseProgram(program)
        set_fixed_uniforms(locations)

        if PRECOMPILE_ALL_SHADER_VARIANTS:
            remaining_variants = tuple(
                name for name in (
                    "scene_sphere", "scene_cube", "scene_torus", "scene_menger", "scene_multi",
                    "fractal_floor_reflect", "multi_reflect", "menger_reflect",
                    "multi_glass", "menger_glass", "multi_scene_optics",
                ) if name != startup_variant
            )
            compile_splash = ShaderCompileSplash()
            try:
                for variant_index, variant_name in enumerate(remaining_variants, start=1):
                    started = time.perf_counter()
                    prefix = f"Shader variant {variant_index}/{len(remaining_variants)}: {variant_name.replace('_', ' ')}"
                    try:
                        compile_splash.update(f"{prefix} — preparing…")
                        if parallel_shader_compile:
                            job = begin_parallel_shader_program(variant_name, "gbuffer" if GBUFFER_MULTIPASS_ENABLED else "forward")
                            try:
                                while True:
                                    elapsed = time.perf_counter() - started
                                    stage = "compiling shaders" if job.get("stage") == "compile" else "linking program"
                                    compile_splash.update(f"{prefix} — {stage} ({elapsed:.1f}s elapsed)")
                                    pygame.event.pump()
                                    finished = poll_parallel_shader_program(job)
                                    if finished is not None:
                                        variant_program = finished
                                        break
                                    time.sleep(0.03)
                            except Exception:
                                release_parallel_shader_job(job)
                                raise
                        else:
                            def report_variant_stage(message, label=prefix, start=started):
                                elapsed = time.perf_counter() - start
                                compile_splash.update(f"{label} — {message} ({elapsed:.1f}s elapsed)")
                                pygame.event.pump()
                            variant_program = create_shader_program(variant_name, report_variant_stage, pass_kind="gbuffer" if GBUFFER_MULTIPASS_ENABLED else "forward")
                        shader_programs[variant_name] = variant_program
                        shader_locations[variant_name] = get_uniform_locations(
                            variant_program, uniform_names, strict=False
                        )
                        compile_splash.update(
                            f"{prefix} — ready in {time.perf_counter() - started:.1f}s"
                        )
                    except Exception as error:
                        shader_build_errors[variant_name] = str(error)
                        print(f"Precompile failed for shader variant {variant_name}: {error}")
                        compile_splash.update(f"{prefix} — FAILED (see console); continuing with other variants")
                        time.sleep(0.35)
            finally:
                compile_splash.close()
                compile_splash = None
            # Creating shader objects does not intentionally change the active
            # program, but rebind the default and restore every uniform explicitly.
            glUseProgram(program)
            set_fixed_uniforms(locations)

        applied_settings = get_settings_snapshot()

        camera = create_camera_position()
        camera_rotation = np.eye(4, dtype=np.float32)
        light_position = create_light_position()
        state = RuntimeState()
        move_speed = MOVE_SPEED

        def capture_bookmark_state():
            """Capture camera, orientation, light, navigation, and view settings."""
            return {
                "camera_position": [float(value) for value in camera],
                "camera_rotation": np.asarray(camera_rotation, dtype=float).tolist(),
                "light_position": [float(value) for value in light_position],
                "move_speed": float(move_speed),
                "settings": {
                    name: (list(globals()[name]) if name in ("CUSTOM_COLOR", "QUATERNION_Z0", "QUATERNION_C") else globals()[name])
                    for name in BOOKMARK_SETTING_NAMES
                },
            }

        def restore_bookmark_view(bookmark):
            """Restore camera and movement state after bookmark settings load."""
            nonlocal move_speed, last_move_speed_setting
            position = np.asarray(bookmark.get("camera_position"), dtype=np.float32)
            rotation = np.asarray(bookmark.get("camera_rotation"), dtype=np.float32)
            saved_light = np.asarray(bookmark.get("light_position"), dtype=np.float32)
            if position.shape != (4,) or rotation.shape != (4, 4) or saved_light.shape != (4,):
                raise ValueError("Bookmark camera, rotation, or light data has invalid dimensions.")
            if not (np.isfinite(position).all() and np.isfinite(rotation).all() and np.isfinite(saved_light).all()):
                raise ValueError("Bookmark contains non-finite camera or light values.")
            camera[:] = position
            camera_rotation[:, :] = rotation
            light_position[:] = saved_light
            requested_speed = float(bookmark.get("move_speed", MOVE_SPEED))
            if not math.isfinite(requested_speed):
                requested_speed = MOVE_SPEED
            move_speed = min(max(requested_speed, MIN_MOVE_SPEED), MAX_MOVE_SPEED)
            # Do not let the normal settings-sync path overwrite the restored
            # runtime speed on the next frame.
            last_move_speed_setting = MOVE_SPEED

        settings = SettingsWindow(
            get_current_state=capture_bookmark_state,
            on_teleport=restore_bookmark_view,
        )
        if shader_build_errors:
            failed_text = ", ".join(sorted(shader_build_errors))
            settings.status.set(f"Startup shader variants failed: {failed_text}. See console; choosing these features will fall back safely.")

        clock = pygame.time.Clock()
        performance_diagnostics = PerformanceDiagnostics()
        print("GPU timer queries:", "available" if performance_diagnostics._gpu_available else "unavailable")
        print("Shader binary cache:", "enabled" if PERSISTENT_SHADER_CACHE_ENABLED else "disabled", "->", SHADER_CACHE_DIRECTORY)
        print("Performance log:", PERFORMANCE_LOG_PATH)

        pygame.mouse.set_visible(True)
        last_camera = camera.copy()
        last_rotation = camera_rotation.copy()
        last_light = light_position.copy()
        last_interaction_time = time.perf_counter()
        preview_quality_level = -1
        preview_de_enabled = None
        last_caption_update = 0.0
        last_render_time = 0.0
        render_retry_after = 0.0
        render_dirty = True
        was_focused = True
        last_settings_visible = False
        last_render_size = tuple(pygame.display.get_window_size())

        while state.running:
            dt = min(clock.tick(60) / 1000.0, 0.05)

            # Process Tkinter events and redraw the settings window.
            if settings is not None:
                settings.update()
                if settings.light_position_changed:
                    target_light = np.asarray(
                        [variable.get() for variable in settings.light_position_vars],
                        dtype=np.float32,
                    )
                    if np.isfinite(target_light).all() and not state.light_grabbed:
                        light_position[:] = target_light
                    settings.light_position_changed = False

            # Poll shader compilation/linking without waiting on the driver. The active
            # renderer keeps drawing its last valid program while the optional variant builds.
            if pending_shader_build is not None:
                try:
                    compile_stage = "compiling vertex/fragment shaders" if pending_shader_build.get("stage") == "compile" else "linking shader program"
                    settings.set_compile_progress(f"Preparing {pending_shader_build.get('variant', 'optical').replace('_', ' ')}: {compile_stage}…", True)
                    finished_program = poll_parallel_shader_program(pending_shader_build)
                    if finished_program is not None:
                        finished_variant = pending_shader_build["variant"]
                        shader_programs[finished_variant] = finished_program
                        shader_locations[finished_variant] = get_uniform_locations(
                            finished_program, uniform_names, strict=False
                        )
                        pending_shader_build = None
                        settings.set_compile_progress(f"{finished_variant.replace('_', ' ')} shader ready.", False)
                        settings.status.set(f"{finished_variant.replace('_', ' ')} shader ready.")
                        settings.settings_changed = True
                except Exception as error:
                    release_parallel_shader_job(pending_shader_build)
                    failed_variant = pending_shader_build.get("variant", "optical")
                    pending_shader_build = None
                    shader_build_errors[failed_variant] = str(error)
                    settings.set_compile_progress("Shader build failed; using previous renderer.", False)
                    if failed_variant == "fractal_floor_reflect":
                        FLOOR_MATERIAL_MODE = "Standard"
                        settings.floor_material_var.set("Standard")
                        settings._publish_floor_settings()
                    else:
                        MULTI_BOUNCE_ENABLED = False
                        settings.multi_bounce_var.set(False)
                        settings._publish_live_material()
                    settings.status.set(f"Could not build {failed_variant} shader; affected optical feature was disabled: {error}")

            if settings.settings_changed:
                render_dirty = True
                if (WIDTH, HEIGHT) != requested_window_size:
                    target_size = (max(320, int(WIDTH)), max(240, int(HEIGHT)))
                    try:
                        resize_renderer_window(*target_size)
                        requested_window_size = target_size
                        settings.status.set(f"Renderer window resized to {target_size[0]}×{target_size[1]}.")
                    except Exception as resize_error:
                        requested_window_size = target_size
                        settings.status.set(f"Could not resize the live OpenGL window ({resize_error}); the renderer window size was not changed. Update WIDTH/HEIGHT in the source if this SDL build cannot resize it.")
                if MOVE_SPEED != last_move_speed_setting:
                    move_speed = min(max(float(MOVE_SPEED), MIN_MOVE_SPEED), MAX_MOVE_SPEED)
                    last_move_speed_setting = MOVE_SPEED
                desired_variant = select_shader_variant(
                    OBJECT_MODE, MATERIAL_MODE, MULTI_BOUNCE_ENABLED
                )
                if desired_variant != active_shader_variant:
                    if desired_variant in shader_build_errors:
                        build_error = shader_build_errors[desired_variant]
                        settings.status.set(
                            f"{desired_variant.replace('_', ' ')} failed to compile: {build_error}. Keeping the last working scene renderer."
                        )
                        if desired_variant == "fractal_floor_reflect":
                            FLOOR_MATERIAL_MODE = "Standard"
                            settings.floor_material_var.set("Standard")
                            settings._publish_floor_settings()
                        elif desired_variant in ("multi_reflect", "multi_glass", "multi_scene_optics", "menger_reflect", "menger_glass"):
                            MULTI_BOUNCE_ENABLED = False
                            settings.multi_bounce_var.set(False)
                            settings._publish_live_material()
                        else:
                            # Scene-family compile failure: restore the object type
                            # represented by the currently active program rather than
                            # binding a shader specialized for a different geometry.
                            active_mode = {
                                "default": "Fractal", "fractal_floor_reflect": "Fractal",
                                "scene_complex_graph": "Complex Function Graph",
                                "scene_sphere": "4D Sphere", "scene_cube": "4D Cube",
                                "scene_torus": "Clifford Torus", "scene_menger": "Menger Sponge",
                                "menger_reflect": "Menger Sponge", "menger_glass": "Menger Sponge",
                                "scene_multi": "Multi-Object Scene", "multi_reflect": "Multi-Object Scene",
                                "multi_glass": "Multi-Object Scene", "multi_scene_optics": "Multi-Object Scene",
                            }.get(_base_shader_variant(active_shader_variant), "Fractal")
                            OBJECT_MODE = active_mode
                            settings.object_mode_var.set(active_mode)
                            settings._publish_live_geometry()
                        settings.settings_changed = True
                        continue
                    try:
                        if desired_variant not in shader_programs:
                            if pending_shader_build is not None:
                                settings.status.set("Optical shader is still compiling; continuing to render the last valid scene.")
                                settings.settings_changed = False
                                last_interaction_time = time.perf_counter()
                                continue
                            if not parallel_shader_compile:
                                # Some 3.3 drivers do not expose KHR/ARB parallel compile.
                                # Compile synchronously with an honest stage indicator instead
                                # of silently unchecking the feature. UI events are pumped at
                                # stage boundaries; the driver can still block inside a stage.
                                def report_sync_compile(message):
                                    settings.set_compile_progress(message, True)
                                    settings.status.set(message)
                                    settings.update()
                                    pygame.event.pump()
                                settings.set_compile_progress(
                                    f"Preparing {desired_variant.replace('_', ' ')} shader…", True
                                )
                                settings.update()
                                pygame.event.pump()
                                compiled_program = create_shader_program(
                                    desired_variant, progress_callback=report_sync_compile,
                                    pass_kind="gbuffer" if GBUFFER_MULTIPASS_ENABLED else "forward"
                                )
                                shader_programs[desired_variant] = compiled_program
                                shader_locations[desired_variant] = get_uniform_locations(
                                    compiled_program, uniform_names, strict=False
                                )
                                settings.set_compile_progress(
                                    f"{desired_variant.replace('_', ' ')} shader ready.", False
                                )
                            else:
                                settings.status.set(f"Compiling {desired_variant.replace('_', ' ')} shader in the background…")
                                settings.set_compile_progress(f"Preparing {desired_variant.replace('_', ' ')}: submitting GPU compiler job…", True)
                                pending_shader_build = begin_parallel_shader_program(
                                    desired_variant, "gbuffer" if GBUFFER_MULTIPASS_ENABLED else "forward"
                                )
                                settings.settings_changed = False
                                last_interaction_time = time.perf_counter()
                                preview_quality_level = -1
                                continue
                        active_shader_variant = desired_variant
                        program = shader_programs[active_shader_variant]
                        locations = shader_locations[active_shader_variant]
                        glUseProgram(program)
                        # Each shader program owns its own uniform state. Re-upload
                        # the full active snapshot on switching; afterwards normal
                        # frames only upload settings whose values actually changed.
                        FIXED_UNIFORMS.update(build_fixed_uniforms())
                        set_fixed_uniforms(locations)
                        applied_settings = get_settings_snapshot()
                        settings.status.set(f"Using {active_shader_variant.replace('_', ' ')} shader variant.")
                    except Exception as error:
                        # Keep the last successfully linked program alive and remember
                        # the failure so a broken variant is not repeatedly recompiled.
                        shader_build_errors[desired_variant] = str(error)
                        if desired_variant == "fractal_floor_reflect":
                            FLOOR_MATERIAL_MODE = "Standard"
                            settings.floor_material_var.set("Standard")
                            settings._publish_floor_settings()
                        else:
                            MULTI_BOUNCE_ENABLED = False
                            settings.multi_bounce_var.set(False)
                            settings._publish_live_material()
                        settings.settings_changed = False
                        active_shader_variant = startup_variant
                        program = shader_programs["default"]
                        locations = shader_locations["default"]
                        glUseProgram(program)
                        set_fixed_uniforms(locations)
                        applied_settings = get_settings_snapshot()
                        settings._update_contextual_controls()
                        settings.status.set(f"Multi-bounce shader unavailable; using single-hit fallback: {error}")
                else:
                    glUseProgram(program)
                    applied_settings = apply_changed_settings(
                        locations,
                        applied_settings,
                    )
                # Keep the live speed inside a newly edited speed range.
                move_speed = min(max(move_speed, MIN_MOVE_SPEED), MAX_MOVE_SPEED)

                settings.settings_changed = False
                render_retry_after = 0.0
                if gbuffer_pipeline is not None:
                    # A settings transition invalidates cached pass history and
                    # gives the multipass renderer a clean retry after transient
                    # driver/FBO failures rather than leaving it disabled forever.
                    gbuffer_pipeline.enabled = True
                    gbuffer_pipeline.history_count = 0
                    gbuffer_pipeline.history_signature = None
                    gbuffer_pipeline.temporal_frame_index = 0
                last_interaction_time = time.perf_counter()
                preview_quality_level = -1

            caption_now = time.perf_counter()
            if caption_now - last_caption_update >= 0.25:
                pygame.display.set_caption(
                    f"{WINDOW_TITLE} | FPS: {clock.get_fps():.1f} | {performance_diagnostics.caption()} | Q{preview_quality_level + 1}/4 | {active_shader_variant}"
                )
                last_caption_update = caption_now

            (
                camera,
                camera_rotation,
                light_position,
                move_speed,
            ) = handle_events(
                camera,
                camera_rotation,
                light_position,
                state,
                move_speed,
                settings,
            )

            if not application_has_focus(settings):
                was_focused = False
                if state.mouse_captured:
                    state.mouse_captured = False
                    pygame.event.set_grab(False)
                    pygame.mouse.set_visible(True)
                    pygame.mouse.get_rel()
                state.light_grabbed = False
                clock.tick(20)
                continue
            if not was_focused:
                render_dirty = True
                was_focused = True

            def _movement_distance_probe(origin, direction):
                if active_shader_variant not in ("default", "fractal_floor_reflect"):
                    return None
                return probe_fractal_movement_distance(
                    program, locations, vao, gbuffer_pipeline,
                    origin, direction, camera_rotation, light_position,
                    quality_level=preview_quality_level,
                )

            camera, camera_rotation = update_camera(
                camera,
                camera_rotation,
                move_speed,
                dt,
                state.mouse_captured,
                distance_probe=_movement_distance_probe,
            )

            light_position = update_light(
                light_position,
                camera,
                camera_rotation,
                state.light_grabbed,
            )

            if state.take_screenshot:
                render_dirty = True
                state.take_screenshot = False
                if settings is not None:
                    settings.window.deiconify()
                    settings.window.lift()

                try:
                    save_high_resolution_screenshot(
                        program,
                        vao,
                        locations,
                        camera,
                        camera_rotation,
                        light_position,
                        settings,
                        gbuffer_pipeline,
                        move_speed=move_speed,
                    )
                except ExportCancelled:
                    pass
                except Exception as error:
                    if settings is not None:
                        settings.status.set(f"Screenshot failed: {error}")
                    print(f"Screenshot failed: {error}")
                preview_quality_level = -1

            if settings.benchmark_requested:
                settings.benchmark_requested = False
                try:
                    results = benchmark_shading_paths(program, vao, locations, camera, camera_rotation, light_position)
                    settings.status.set("Benchmark complete: " + " | ".join(results))
                except Exception as error:
                    settings.status.set(f"Benchmark failed: {error}")

            # Adaptive preview: quickly reduce iteration, step, shadow and AA
            # costs while the camera/light is moving, then restore full quality
            # after a short idle settle period for refinement.
            now = time.perf_counter()
            moved = (not np.allclose(camera, last_camera, atol=1e-5)
                     or not np.allclose(camera_rotation, last_rotation, atol=1e-5)
                     or not np.allclose(light_position, last_light, atol=1e-5))
            if moved:
                render_dirty = True
                last_interaction_time = now
                last_camera = camera.copy()
                last_rotation = camera_rotation.copy()
                last_light = light_position.copy()
            quiet_time = now - last_interaction_time
            desired_quality_level = (
                0 if quiet_time < 0.12 else
                1 if quiet_time < 0.30 else
                2 if quiet_time < 0.65 else 3
            )
            if desired_quality_level != preview_quality_level or preview_de_enabled != DISTANCE_ESTIMATION_ENABLED:
                render_dirty = True
                if gbuffer_pipeline is not None:
                    gbuffer_pipeline.history_count = 0
                    gbuffer_pipeline.history_signature = None
                    gbuffer_pipeline.temporal_frame_index = 0
                glUseProgram(program)
                preview_quality_level = desired_quality_level
                preview_de_enabled = DISTANCE_ESTIMATION_ENABLED
                if preview_quality_level == 0:
                    iteration_cap = min(MAX_ITERATION, 72)
                    step_cap = min(MAX_STEPS, 100)
                    shadow_cap = min(SHADOW_STEPS, 1)
                    shading_iteration_cap = min(SHADING_ITERATION_LIMIT, 24)
                    aa_setting = 0
                elif preview_quality_level == 1:
                    iteration_cap = min(MAX_ITERATION, max(128, MAX_ITERATION // 3))
                    step_cap = min(MAX_STEPS, max(180, MAX_STEPS // 3))
                    shadow_cap = min(SHADOW_STEPS, max(4, SHADOW_STEPS // 4))
                    shading_iteration_cap = min(SHADING_ITERATION_LIMIT, 48)
                    aa_setting = 0
                elif preview_quality_level == 2:
                    iteration_cap = min(MAX_ITERATION, max(220, (MAX_ITERATION * 3) // 4))
                    step_cap = min(MAX_STEPS, max(300, (MAX_STEPS * 3) // 4))
                    shadow_cap = min(SHADOW_STEPS, max(8, (SHADOW_STEPS * 3) // 4))
                    shading_iteration_cap = min(SHADING_ITERATION_LIMIT, 96)
                    aa_setting = 0
                else:
                    iteration_cap = MAX_ITERATION
                    step_cap = MAX_STEPS
                    shadow_cap = SHADOW_STEPS
                    shading_iteration_cap = SHADING_ITERATION_LIMIT
                    aa_setting = int(ANTI_ALIASING)
                if OBJECT_MODE != "Fractal":
                    step_cap = GEOMETRY_RENDER_STEP_BUDGET
                # A DE sample's orbit classification is the geometry test, not
                # merely a shading estimate. Keep it at full iteration quality
                # during motion; lower only the normal/shadow shading budget.
                if OBJECT_MODE == "Fractal" and DISTANCE_ESTIMATION_ENABLED:
                    iteration_cap = MAX_ITERATION
                    step_cap = MAX_STEPS
                glUniform1i(locations["uMaxIteration"], int(iteration_cap))
                glUniform1i(locations["uMaxSteps"], int(step_cap))
                glUniform1i(locations["uShadowSteps"], int(shadow_cap))
                glUniform1i(locations["uShadingIterationLimit"], int(shading_iteration_cap))
                glUniform1i(locations["uAntiAliasing"], int(aa_setting))
                if OBJECT_MODE == "Fractal" and preview_quality_level < 2 and not DISTANCE_ESTIMATION_ENABLED:
                    if PREVIEW_TRAVERSAL_MODE == "Larger steps (same range)":
                        preview_step_scale = max(1.0, float(MAX_STEPS) / max(float(step_cap), 1.0))
                        preview_length_scale = 1.0
                    else:  # Stop sooner, retaining the configured physical step size.
                        preview_step_scale = 1.0
                        preview_length_scale = max(0.05, min(1.0, float(step_cap) / max(float(MAX_STEPS), 1.0)))
                else:
                    # Never enlarge DE steps or truncate the DE ray while previewing.
                    preview_step_scale = 1.0
                    preview_length_scale = 1.0
                glUniform1f(locations["uPreviewStepScale"], float(preview_step_scale))
                glUniform1f(locations["uPreviewLengthScale"], float(preview_length_scale))

            # Tk and the OpenGL renderer share the main thread. When Settings is
            # open, cap redraws to 15 FPS so expensive full-quality GPU draws do
            # not starve wheel/keyboard events or make scrolling feel sticky.
            settings_visible = False
            if settings is not None:
                try:
                    settings_visible = (
                        settings.window.state() not in ("withdrawn", "iconic")
                        and bool(settings.window.winfo_viewable())
                    )
                except tk.TclError:
                    settings_visible = False
            if settings_visible and not last_settings_visible:
                render_dirty = True
            last_settings_visible = settings_visible
            render_interval = (1.0 / 15.0) if settings_visible else 0.0
            render_now = time.perf_counter()
            window_size_now = tuple(pygame.display.get_window_size())
            if window_size_now != last_render_size:
                last_render_size = window_size_now
                if int(window_size_now[0]) > 0 and int(window_size_now[1]) > 0:
                    WIDTH, HEIGHT = max(320, int(window_size_now[0])), max(240, int(window_size_now[1]))
                    requested_window_size = (WIDTH, HEIGHT)
                    if settings is not None:
                        settings.sync_window_dimensions(WIDTH, HEIGHT)
                    render_dirty = True
            temporal_pending = bool(
                not settings_visible and TEMPORAL_AA_ENABLED and GBUFFER_MULTIPASS_ENABLED
                and gbuffer_pipeline is not None and getattr(gbuffer_pipeline, "enabled", False)
                and gbuffer_pipeline.history_count < max(1, TEMPORAL_AA_MAX_HISTORY)
            )
            if ((render_dirty or temporal_pending) and render_now >= render_retry_after
                    and (render_interval == 0.0 or render_now - last_render_time >= render_interval)):
                try:
                    render_frame(
                        program,
                        vao,
                        locations,
                        camera,
                        camera_rotation,
                        light_position,
                        diagnostics=performance_diagnostics,
                        camera_postprocess=camera_postprocess,
                        gbuffer_pipeline=gbuffer_pipeline,
                        shader_variant=active_shader_variant,
                        settings_window=settings,
                    )
                    last_render_time = render_now
                    render_dirty = False
                    render_retry_after = 0.0
                except Exception as render_error:
                    print(f"Frame render failed: {render_error}", flush=True)
                    if settings is not None:
                        try:
                            settings.status.set(f"Rendering recovered from an error: {render_error}")
                        except tk.TclError:
                            pass
                    # If the deferred pipeline was active, retry the next frame
                    # through the known forward fallback instead of leaving the
                    # last image frozen after a transient FBO/driver error.
                    if gbuffer_pipeline is not None and getattr(gbuffer_pipeline, "enabled", False):
                        gbuffer_pipeline.enabled = False
                        gbuffer_pipeline.history_count = 0
                        gbuffer_pipeline.history_signature = None
                    # Keep retrying at a modest rate. This leaves the event loop
                    # responsive and allows a driver/FBO hiccup to recover rather
                    # than freezing the last frame until another setting changes.
                    render_dirty = True
                    render_retry_after = render_now + 0.5
                    try:
                        recovery_width, recovery_height = pygame.display.get_window_size()
                        glBindFramebuffer(GL_FRAMEBUFFER, 0)
                        glViewport(0, 0, max(1, recovery_width), max(1, recovery_height))
                        glUseProgram(0)
                    except Exception:
                        pass
                    last_render_time = render_now

    finally:
        if compile_splash is not None:
            compile_splash.close()
        # Release an in-flight optional shader job before destroying the GL context.
        if pending_shader_build is not None and pygame.display.get_init() and pygame.display.get_surface():
            release_parallel_shader_job(pending_shader_build)
            pending_shader_build = None
        # Delete OpenGL resources before destroying the context.
        if "performance_diagnostics" in locals() and pygame.display.get_init() and pygame.display.get_surface():
            performance_diagnostics.close()
        if gbuffer_pipeline is not None and pygame.display.get_init() and pygame.display.get_surface():
            gbuffer_pipeline.close()
        if camera_postprocess is not None and pygame.display.get_init() and pygame.display.get_surface():
            camera_postprocess.close()
        if pygame.display.get_init() and pygame.display.get_surface():
            if vbo is not None:
                glDeleteBuffers(1, [vbo])

            if vao is not None:
                glDeleteVertexArrays(1, [vao])

            # Delete all cached shader variants exactly once while the context
            # is still alive.
            if shader_programs:
                for shader_program in set(shader_programs.values()):
                    glDeleteProgram(shader_program)
            elif program is not None:
                glDeleteProgram(program)
            for fallback_program, _fallback_locations in tuple(_FORWARD_FALLBACK_PROGRAMS.values()):
                try:
                    glDeleteProgram(fallback_program)
                except Exception:
                    pass
            _FORWARD_FALLBACK_PROGRAMS.clear()

        if settings is not None:
            settings.destroy()
        pygame.quit()


if __name__ == "__main__":
    if build_executable_if_requested():
        raise SystemExit(0)
    main()
