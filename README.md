# Oroneta Live

A security drone flock in a simulated port, running in your browser: **<https://oroneta.github.io/live/>**

Drones and towers talk by radio, not over the internet. The radio is [ARIS](https://github.com/aris-radio), open and created for this project.

Give an order and watch it jump from tower to tower. Send an intruder, start a fire, switch off a tower and see how the flock answers. The port, the flights and the radio waves are simulated; the engine and the radio code are the ones of Oroneta.

This repository only holds the built page.

- `aris-air.wasm` is GPL-2.0-or-later and links the library of ARIS. Its source is in [`aris-air-source`](aris-air-source) and in [lib-protoarisr-c](https://github.com/aris-radio/lib-protoarisr-c/tree/2c6c58f3103f1f522c7d13da1ce5fa882c1a2438), at the commit `2c6c58f`, the library of the ARIS firmware 2.4.2.
- Everything else: (c) Oroneta, all rights reserved.
