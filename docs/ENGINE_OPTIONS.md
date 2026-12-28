# Optional engine modes

Click **ENGINE** below the mixer to change the nine options. The panel groups
them by tone, motion and drive, and space. Each switch follows host automation.
Use Tab to move between switches and Space to toggle. Close or Escape returns
to the instrument.

![Engine panel with three options enabled](assets/screenshots/engine-options.png)

You can also choose the switches from the host's automation parameter list or use
`apply_batch` in [agent control](AGENT_CONTROL.md). Each defaults to off,
including when loading a session or preset saved before the switch existed.
Preset files include only enabled engine switches. Turn all switches off before
saving a preset for an older version. An enabled switch requires a version that
recognizes its ID. Host sessions retain every switch. Existing knob ranges
and IDs stay the same.
Set modes before playing a note. Switching algorithms while playing can change
the waveform abruptly or clear the affected effect's history.

Example for the line-oriented control interface

```json
{"version":1,"op":"apply_batch","values":{"engine.tracking_filter":true}}
```

## Tracking Filter (`engine.tracking_filter`)

Compensate the four-pole filter feedback as cutoff and drive change. With self-oscillation on, this keeps ringing closer to the played pitch. High-pass modes subtract the driven pole outputs for stronger low-frequency rejection.

## Progressive Distortion (`engine.progressive_distortion`)

Enable distortion and raise its mix and drive. At zero drive the signal passes through unchanged. Soft, Clip and Fold use gradual gain curves, Bitcrush blends adjacent resolutions and Decimate keeps its hold time consistent across project rates.

## Fourier Waves (`engine.fourier_waves`)

Use a pitch-dependent harmonic bank for saw and pulse waveforms, including the saw component of Saw Triangle. The harmonic limit follows detune and pitch bends to reduce foldover at high notes.

## Spread Unison (`engine.spread_unison`)

Distribute oscillator copies across a shared detune and stereo span. Pan moves the entire image to either endpoint. With unison off, only the pan law changes for stereo stacks.

## Static Chorus (`engine.static_chorus`)

Override chorus depth with zero while keeping the delay and feedback. Turn this off to restore the automated depth without rescaling it.

## Diffuse Delay (`engine.diffuse_delay`)

Use prewarped feedback filters and three diffusion stages per channel. At full ping-pong spread the first echo starts on the left from the mono sum, then alternates. Opposite-polarity signals cancel at this setting.

## Matrix Room (`engine.matrix_room`)

Add early stereo reflections and feed the eight delayed returns through an orthogonal mixing matrix. Damping follows project sample rate. Changing room or delay mode clears that effect’s history.

## Curved Envelopes (`engine.curved_envelopes`)

Use curved attack and decay segments with a quadratic release for amplitude and modulation envelopes. A voice takes the current shape on retrigger. Changing the switch during a release leaves that tail alone.

## Rounded Glide (`engine.rounded_glide`)

Ease the first and last tenth of a pitch slide, keeping the midpoint and arrival time. Each slide takes the current setting when it starts. Velocity glide is unchanged.
