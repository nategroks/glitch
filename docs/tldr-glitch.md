# glitch

> Animated vaporwave system information.
> Configurable shapes and colors via `~/.config/glitch/`.
> More information: `man glitch`.

- Show the options:

`glitch --help`

- Run with default animation:

`glitch`

- Run once (single frame, then exit):

`glitch --once`

- Set animation speed in milliseconds:

`glitch --speed 80`

- Use environment variable for speed:

`GLITCH_SPEED=200 glitch`

- Lock the cellular automaton that populates the glyph field:

`glitch --ca life`

- Turn the automaton off and go back to plain jitter noise:

`glitch --ca off`

- Leave out the wolf (she runs, rears and howls in the image lane by default):

`glitch --no-wolf`

- Print one plain-text frame (no colours or animation), e.g. for a log or a dumb terminal:

`TERM=dumb glitch`

- Rebuild with new shape or colors after editing config:

`./scripts/install.sh`
