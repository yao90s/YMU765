# Audio decoders

> 仓库归档版。“本地归档”指原工程的验证材料或构建产物，未随仓库上传。

| Files | Upstream and revision | License notices |
| --- | --- | --- |
| `dr_libs/dr_mp3.h`, `dr_libs/dr_flac.h` | [dr_libs at `dfbebc3`](https://github.com/mackron/dr_libs/tree/dfbebc36e7a17a0f9511798c1bd77d96f0e74413) | dr_libs license（本地归档） and the notices at the end of each header. |
| `helix/libhelix-aac`, `helix/ConfigHelix.h`, `helix/utils` | [codec-helix at `1c98fa0`](https://github.com/pschatzmann/codec-helix/tree/1c98fa0739f846d08918a292d959003196ff400e) | RealNetworks notices in the AAC source（本地归档） and the upstream repository license（本地归档）. |

The firmware builds the Helix AAC-LC core with the portable fixed-point routines and RT-Thread allocation. Local Helix changes select the RT-Thread build and use relative include paths. The SBR sources and Arduino wrappers are outside the firmware build.

WAV, MP3, M4A and FLAC share the firmware's PCM output path. The VGM register translators drive the YMU765's hardware voices. For YM2608 ADPCM-B, the project decoder renders embedded Delta-T samples to stereo PCM16 and mixes them on the MA-5 with FM, SSG and rhythm during playback. [PCM output](../applications/music_pcm.c) · [VGM playback](../applications/music_vgm.c) · [OPNA ADPCM-B](../applications/opna_adpcm.c)
