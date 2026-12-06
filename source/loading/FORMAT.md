# Loading clip format (M2V1)

`loading.wpk`: little-endian `char magic[4] = "M2V1"`, `u32 fps`, `u32 count`, `u32 reserved = 0`; then `count` contiguous entries, each `u64` absolute byte offset and `u32` byte length. Contiguous independent WebP RIFF payloads follow the index, in frame order, with no padding between payloads. The source files must be named `000000.webp`, `000001.webp`, etc. Limits: 1–100000 frames, 8 MiB per frame, 1920×1080 decoded, and 1–60 fps that evenly divides 48000. Animated WebP is not a frame payload.

`loading.wav`: ordinary WAV with uncompressed 48 kHz stereo signed 16-bit little-endian PCM, exactly `count × (48000 / fps)` sample frames. Each video frame represents `48000 / fps` audio sample frames. Export or trim/pad the audio to that length before packing; the packer does not modify it.
