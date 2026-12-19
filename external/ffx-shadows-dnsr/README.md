# AMD FidelityFX shadow denoiser

Three headers of the [FidelityFX Denoiser](https://github.com/GPUOpen-Effects/FidelityFX-Denoiser) v1.1 (commit `79d3175530c92865ab7788f1f588f12268e3ed8f`), copied unchanged from its `ffx-shadows-dnsr/` folder. MIT licence, in `LICENSE.txt`.

They turn one shadow ray per pixel into a soft shadow: `ffx_denoiser_shadows_tileclassification.h` blends in earlier frames, `ffx_denoiser_shadows_filter.h` blurs what is still uncertain, and `ffx_denoiser_shadows_util.h` holds what both use. The fourth header, `_prepare.h`, isn't copied: our shader packs its rays into bits itself.

A few HLSL headers, so they're copied rather than added as a submodule, like stb (owner-approved on 2026-12-19). Only `shaders/RayShadows.hlsl` includes them. The shader compiler finds them through its `--external` folder.

To update them, copy the files from a newer release and change the version and commit above.
