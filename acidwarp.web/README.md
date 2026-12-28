# Acidwarp Web

WebGL/Emscripten port of the classic Acidwarp visual effects program.

Press `D` (or the `D` touch button) to start the repeating Mandelbrot dive. Press `Z` to cycle through 200×, 1,000×, and experimental 10,000× dives; each change restarts the dive. Press `R` to compare the direct shader with the hybrid perturbation prototype. Where float textures are available, WASM computes one double-precision reference orbit per frame and WebGL renders each pixel's deviation, rebasing when needed; otherwise the direct shader remains at 200×. At higher depths the direct shader loses precision, so use `R` primarily to compare at 200×. The desktop OpenGL renderer supports a deeper route.

## Building

### Prerequisites

Install the Emscripten SDK:

```bash
git clone https://github.com/emscripten-core/emsdk.git
cd emsdk
./emsdk install latest
./emsdk activate latest
cd ..
```

### Build

```bash
source emsdk/emsdk_env.sh
./build.sh
```

### Test Locally

```bash
python3 -m http.server 9090
# Open http://localhost:9090
```

## Deploying to GitHub Pages

The `index.html` file is included in the repo. To enable GitHub Pages:

1. Go to your repo Settings → Pages
2. Set Source to "Deploy from a branch"
3. Select `main` branch and `/acidwarp.web` folder
4. Save

Your site will be available at `https://YOUR_USERNAME.github.io/acidwarp/`

## Files

- `acidwarp.c` - Main source with WebGL shaders
- `build.sh` - Build script
- `shell.html` - Emscripten HTML template
- `index.html` - Built output (commit this for GitHub Pages)
- `index.js` / `index.wasm` - Build artifacts (gitignored)
