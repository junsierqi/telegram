# SpeexDSP microphone processing

This directory contains the floating-point preprocessor, its FFT/filter-bank dependencies,
and the echo implementation required by the upstream preprocessor object. Echo cancellation,
automatic gain control and voice activity detection are not enabled by our wrapper.

Source: https://github.com/xiph/speexdsp/tree/1b28a0f61bc31162979e1f26f3981fc3637095c8
(tag SpeexDSP-1.2.1). `upstream.json` records the original files and SHA-256 hashes.
Those files are unmodified. `CMakeLists.txt` and `include/speex/speexdsp_config_types.h`
are repository build adapters. See `COPYING` and the individual source notices for licensing.
Include these notices in binary distributions.

`client_audio_processing` is a separate static C++ library without Qt or platform UI.
It processes 48 kHz signed 16-bit mono microphone frames, 480 samples per frame.
The current suppression limit is -20 dB. This is our processing implementation;
it does not claim to reproduce Telegram's WebRTC audio algorithm.
