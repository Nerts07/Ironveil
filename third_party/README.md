# Third-party code

| Folder | What | Version | Licence |
|---|---|---|---|
| `metal-cpp` | Apple's C++ interface to Metal | tag `release/metal-cpp_macOS15.2_iOS18.2`, commit `9b4029d993648571595451f3b965c7c438fb7dc4`, from github.com/apple/metal-cpp | Apache-2.0 |
| `DirectX-Headers` | Microsoft's Direct3D 12 definitions, with a small Windows type layer for other systems | tag `v1.621.0`, commit `4f308ef5a88aa602c512e5a1bf47801db851d79c`, from github.com/microsoft/DirectX-Headers | MIT |

The files are unchanged.

- **metal-cpp:** only the `SingleHeader` script was left out. Pick the version that matches the macOS SDK in use, which is 15.5 here.
- **DirectX-Headers:** only the headers the engine includes are here. The package has no DXGI interfaces, so `frontend/dxgi/dxgi_native.h` declares them for macOS.
