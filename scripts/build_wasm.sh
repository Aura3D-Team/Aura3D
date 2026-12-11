#!/usr/bin/env bash
# build_wasm.sh — Build Aura3D for WebAssembly (Emscripten → WebGPU)
#
# The page needs a browser with WebGPU: https://caniuse.com/webgpu
#
# Prerequisites
#   • EMSDK env var set (source $EMSDK/emsdk_env.sh)
#   • wma and ink built with Emscripten and their CMake config available.
#     Place them under $WASM_DEPS_PREFIX (default: /usr/local/wasm, matching
#     the arthurrl/vulkan-dev:lts container's layout -- see ci.yml/release.yml).
#     Example:
#       emcmake cmake -B build-wma-wasm <wma-src> -DCMAKE_INSTALL_PREFIX=/usr/local/wasm
#       cmake --build build-wma-wasm --target install
#
# Usage
#   ./scripts/build_wasm.sh [--release] [--debug] [--serve]
#   --release       RelWithDebInfo build (default)
#   --debug         Debug build (larger output, source maps, -sASSERTIONS=1
#                   so aborts report a real message instead of "undefined")
#   --serve         Start a local server after build (requires Python 3)
#   --asyncify      Enable Asyncify (only needed if the app ever blocks
#                   synchronously inside the frame callback; costs build
#                   time/output size, and forces the main loop onto a
#                   setTimeout-based scheduler instead of requestAnimationFrame)
#   --prefix PATH   Override WASM deps prefix (wma, ink)
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(dirname "$SCRIPT_DIR")"

BUILD_TYPE="Release"
SERVE=0
ASYNCIFY="OFF"
WASM_DEPS_PREFIX="${WASM_DEPS_PREFIX:-/usr/local/wasm}"

while [[ $# -gt 0 ]]; do
  case "$1" in
    --debug)        BUILD_TYPE="Debug"; shift ;;
    --release)      BUILD_TYPE="Release"; shift ;;
    --serve)        SERVE=1; shift ;;
    --asyncify)     ASYNCIFY="ON"; shift ;;
    --prefix)       WASM_DEPS_PREFIX="$2"; shift 2 ;;
    *)              shift ;;
  esac
done

# Sanity checks
if [[ -z "${EMSDK:-}" ]]; then
  echo "❌  EMSDK is not set. Source the Emscripten environment first:"
  echo "      source \$EMSDK/emsdk_env.sh"
  exit 1
fi

EMCMAKE="$(command -v emcmake 2>/dev/null || true)"
if [[ -z "$EMCMAKE" ]]; then
  echo "❌  emcmake not found. Is Emscripten in your PATH?"
  exit 1
fi

echo "▶  Emscripten : $EMSDK"
echo "▶  Build type : $BUILD_TYPE"
echo "▶  Asyncify   : $ASYNCIFY"
echo "▶  Deps prefix: $WASM_DEPS_PREFIX"
echo ""

BUILD_DIR="$ROOT/build/wasm-${BUILD_TYPE,,}"

# Configure
#
# CMAKE_FIND_ROOT_PATH_MODE_PACKAGE=BOTH: the Emscripten toolchain file
# defaults find_package() to searching only its own sysroot, which would
# never see wma/ink installed under WASM_DEPS_PREFIX.
#
# CMAKE_PREFIX_PATH also includes /usr/local: nlohmann_json (pulled in
# transitively by ink-config.cmake) is header-only and only installed under
# the native prefix in this container, not under WASM_DEPS_PREFIX.
emcmake cmake -S "$ROOT" -B "$BUILD_DIR" \
  -G Ninja \
  -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
  -DCMAKE_PREFIX_PATH="$WASM_DEPS_PREFIX;/usr/local" \
  -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=BOTH \
  -DAURA_WASM_ASYNCIFY="$ASYNCIFY" \
  -DAURA_WASM_OUTPUT_NAME="Aura3D" \
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON

# Build
cmake --build "$BUILD_DIR" -- -j"$(nproc)"

echo ""
echo "✅  WASM build complete."
echo "    Output: $BUILD_DIR/pkg/Aura3D.js + Aura3D.wasm"
echo ""

# Copy the root index.html next to the pkg/ output for easy serving
cp "$ROOT/index.html" "$BUILD_DIR/"

# Optional local server
if [[ "$SERVE" -eq 1 ]]; then
  echo "▶  Starting HTTP server at http://localhost:8080 (Ctrl-C to stop)"
  cd "$BUILD_DIR"

  # Plain `python3 -m http.server` is NOT enough. ink propagates -pthread as an
  # INTERFACE option, so Emscripten emits
  #     new WebAssembly.Memory({..., shared:true})
  # and a shared memory needs SharedArrayBuffer. Browsers only expose
  # SharedArrayBuffer to a *cross-origin isolated* page, which requires both
  # headers below -- without them the module throws on instantiation and the
  # canvas stays blank with no obvious cause.
  #
  # Any real deployment (GitHub Pages, nginx, S3+CloudFront, ...) must send
  # these same two headers, or the build will not run there either.
  python3 - <<'PY'
import functools, http.server, socketserver

class CrossOriginIsolatedHandler(http.server.SimpleHTTPRequestHandler):
    def end_headers(self):
        self.send_header("Cross-Origin-Opener-Policy", "same-origin")
        self.send_header("Cross-Origin-Embedder-Policy", "require-corp")
        # Emscripten's glue fetches the .wasm; keep it out of the disk cache so
        # a rebuild is picked up without a hard refresh.
        self.send_header("Cache-Control", "no-store")
        super().end_headers()

socketserver.TCPServer.allow_reuse_address = True
with socketserver.TCPServer(("", 8080), CrossOriginIsolatedHandler) as httpd:
    print("    (serving with COOP/COEP so SharedArrayBuffer is available)")
    httpd.serve_forever()
PY
fi
