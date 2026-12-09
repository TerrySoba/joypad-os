# bt2gameport — Bluetooth controller → PC game port

Firmware for the BT2Gameport PCB: a Pico W (or Pico 2 W) receives a Bluetooth
controller (DualSense, DS4, Xbox, 8BitDo, …) and drives a 15-pin IBM PC game port.
It also reads up to two Wii Classic Controllers connected by cable.

```
make bt2gameport_pico_w     # or bt2gameport_pico2_w
# -> releases/joypad_os_<commit>_bt2gameport_pico_w.uf2
```

Flash: hold BOOTSEL while plugging the Pico into USB, then copy the `.uf2` to the
`RPI-RP2` drive. Once firmware is running, sending `B` on the USB serial console
reboots straight into the bootloader.

## Hardware mapping

| Function | Pico pin | Game port |
|---|---|---|
| MCP4352 SCK / SDI / CS (SPI0) | GP2 / GP3 / GP5 | — |
| Rheostat W0 / W1 / W2 / W3 | — | X1 (3) / Y1 (6) / X2 (11) / Y2 (13) |
| Button A1 / A2 / B1 / B2 (BSS138, high = pressed) | GP16 / GP17 / GP18 / GP19 | 2 / 7 / 10 / 14 |
| J2: Wii Classic Controller, SDA / SCL (I2C0) | GP12 / GP13 | — |
| J3: Wii Classic Controller, SDA / SCL (I2C1) | GP14 / GP15 | — |
| User button (to GND) | GP22 | — |
| Status LED | GP26 | — |

Assumes the **MCP4352-104** (100 kΩ) variant. Axis range is
`GAMEPORT_STEP_MIN..GAMEPORT_STEP_MAX` (0..256) in `gameport_device.h`.

## Pairing a DualSense

The adapter scans at power-on. On the controller hold **Create + PS** until the
lightbar flashes quickly. Once it's paired, pressing PS reconnects it. Click the
board button to scan again for 60 s (for a second controller). Hold the button for
1.5 s to forget all pairings.

## Wii Classic Controllers

Connect a Classic Controller or Classic Controller Pro to **J2** or **J3**, or one to
each. Controllers can be plugged in at any time, with no pairing. Leave the sticks and
triggers alone while plugging in, because their resting positions are measured then.

J2 and J3 are 4-pin JST-SH (1 mm) connectors in Qwiic/STEMMA QT order:

| Pin | 1 | 2 | 3 | 4 |
|---|---|---|---|---|
| J2 and J3 | GND | 3.3 V | SDA | SCL |

- **Use 3.3 V only, never 5 V.** Wire colors in Wii cables vary, so check them with a
  meter instead of relying on color.
- **Pull-ups:** the board has none, and the Pico's built-in ones are weak. SDA and SCL
  each need a resistor to 3.3 V, about 2.2-10 kΩ. Many Wii adapters include them, such
  as Adafruit's Wii Nunchuck Breakout Adapter (10 kΩ, STEMMA QT). Its guide only
  mentions the Nunchuk, but the Classic Controller uses the same plug and I2C address.
- **One controller per connector:** they all use address 0x52, so two can't share one.
- **Other Wii accessories**, such as the Nunchuk, are ignored.

| Classic Controller | Classic Controller Pro | Used as (DualSense name) |
|---|---|---|
| b, a, y, x | b, a, y, x | Cross, Circle, Square, Triangle |
| L, R (analog) | ZL, ZR (on/off) | L2, R2 |
| ZL, ZR | L, R | L1, R1 |
| −, +, Home | −, +, Home | Create, Options, PS |

The D-pad and sticks work as usual. There are no stick buttons (L3/R3) and no rumble.
The hotkeys are the same: for example, hold **− and D-pad Down** to change modes.

**Players:** Wii and Bluetooth controllers can be used together. Whichever is used first
(button, trigger or stick) becomes controller 1, so one left plugged in doesn't take
that place until you use it. Modes 1, 2 and 4 only use controller 1. To change the
order, disconnect controller 1; controller 2 then moves up.

If a controller isn't detected or keeps dropping out, check the pull-ups and use a
shorter cable. The USB serial console shows `[wii_classic]` messages when controllers
connect or disconnect. To slow the bus down, lower `WII_CLASSIC_I2C_HZ` in
`wii_classic_host.h` (100000 by default).

## Modes

| # | Mode | Axes | Buttons |
|---|---|---|---|
| 1 | 4-axis 4-button (default) | X1/Y1 = left stick + D-pad, X2/Y2 = right stick | Cross, Square, Circle, Triangle (L1/R1/L2/R2 off) |
| 2 | 2-axis 2-button | X1/Y1 = left stick + D-pad, X2/Y2 open (absent) | Cross, Square (Circle, Triangle, L1/R1/L2/R2 off) |
| 3 | 2 players | controller 1 → joystick A, controller 2 → joystick B | per controller as mode 2 |
| 4 | Thrustmaster FCS | X1/Y1 = left stick, X2 = right stick X, Y2 = D-pad hat | as mode 1 |
| 5 | Gravis GamePad Pro (GrIP) | none (all open); D-pad or left stick = digital D-pad | 10, see below |
| 6 | Gravis Xterminator (GrIP) | none (all open); sticks, triggers and D-pad sent digitally | 11, see below |

To switch modes, hold **Create + D-pad Down/Up** (~0.7 s) or double-click the board
button. The controller rumbles and the board LED flashes N times for mode N. The
mode is saved to flash.

**8BitDo M30:** outside Switch mode it sends its D-pad as a left stick. The firmware
turns that back into a D-pad, so the hotkeys work. In modes 4 and 6 the D-pad
therefore moves the hat, not X1/Y1. To move X1/Y1 with it instead, hold
**− + D-pad Left** (~0.7 s) so the D-pad acts as the left stick; this is saved too.

### Mode 5: Gravis GamePad Pro

A digital mode that needs no extra hardware. It sends GrIP packets over the button
lines, like a GamePad Pro with its switch set to GrIP. Controller 1 uses pins 2
(clock) and 7 (data) and always transmits. Controller 2 uses pins 10 and 14, and
only transmits while it's connected.

| Controller | Cross | Circle | Square | Triangle | L1 / R1 | L2 / R2 | Create | Options |
|---|---|---|---|---|---|---|---|---|
| GamePad Pro | Yellow | Green | Red | Blue | L1 / R1 | L2 / R2 | Select | Start |

An **8BitDo M30** (Bluetooth, not Switch mode) has its own layout in this mode:

| GamePad Pro | Blue | Green | Yellow | Red | L1 | R1 | L2 | R2 | Select | Start |
|---|---|---|---|---|---|---|---|---|---|---|
| M30 | Y | C | B | A | X | Z | L | R | − | + |

A remap (see [Remapping buttons](#remapping-buttons)) replaces this layout for as
long as it's active; rapid-fire alone keeps it.

- **Up + Left in the Gravis diagnostics:** they show only Up or only Left, although
  the pad sends both. Games and `joystick.exe` (DirectX 8 SDK) see the diagonal.

- **The PC needs GrIP support:** a Gravis driver in Windows (Xperience 4.4 lists the
  GamePad Pro and Windows 98, but not whether it means the game port version), a DOS
  game with GamePad Pro support, or Linux's `grip` module. Without it, the signals
  look like random button presses, so switch to another mode.
- **Create is also a hotkey button:** holding Create + D-pad for about 0.7 s switches
  modes (Up/Down) or swaps the D-pad and stick (Left/Right). Holding Create + Square
  or Triangle for 2 s opens the rapid-fire or remap setup (see
  [Remapping buttons](#remapping-buttons)). Shorter presses go to the game as usual.
- **If Start and Select are reversed:** swap `GRIP_GPP_BIT_SELECT` and
  `GRIP_GPP_BIT_START` in `grip_gpp.h`. The reference sources disagree on their order.
- **If the signal is unreliable:** try changing `GRIP_TX_CLOCK_HZ` in `grip_tx.h`
  (22500 by default; real pads use 20-25 kHz).

### Mode 6: Gravis Xterminator Digital

Also GrIP, with the same wiring and two-controller rules as mode 5, but it adds
analog controls. In Windows 98, install the Gravis driver (Xperience) and add
**Gravis Xterminator Digital GamePad** under Game Controllers.

| Controller | Xterminator | In Windows |
|---|---|---|
| Left stick | Analog pad | X / Y |
| L2 / R2 | Left / right flipper | one shared axis; pressing both equally cancels out |
| D-pad | Hat 1 | POV |
| Right stick | Hat 2 (digital, 8 directions) | two extra axes |
| Cross, Circle, Square, Triangle | Buttons 1-4 | 1-4 |
| L1, R1 | Buttons 5, 6 | 5, 6 |
| L3, R3 | Buttons 7, 8 | 7, 8 |
| Create, Options, PS or touchpad | Buttons 9-11 | 9-11 |

- **Resolution:** the stick has 57 steps per axis (`GRIP_XT_STICK_RANGE` in
  `grip_xt.h`) and each trigger has 64. The stick stays away from the ends of its
  0-63 field, as real pads do. The Gravis driver stretches it to full travel once
  you've moved the stick to its edges.
- **If an axis jumps to center at the edge:** try 19 for `GRIP_XT_STICK_RANGE`.
- **Throttle:** stays at its center (`GRIP_XT_THROTTLE` in `grip_xt.h`), because a
  controller has no control that stays where you leave it.
- **Create hotkeys** work as in mode 5.
- **If the signal is unreliable:** try changing `GRIP_TX_XT_STEP_US` in `grip_tx.h`
  (10 by default). Raise it a little if the PC misses changes; lower it if the driver
  times out.

## Remapping buttons

These work in every mode. On a Switch or Wii Classic controller, Create, Options,
Square and Triangle are −, +, Y and X. On an 8BitDo M30 they are −, +, X and Y.
Remaps and rapid-fire rates are lost at power-off.

**Remap:** use this outside a game. Until you save or cancel, the PC keeps seeing the
controllers' last state, usually with the entry buttons held down.

1. Hold **Create + Triangle** for 2 s until the controller rumbles, then let go.
   Controllers without rumble (Wii, 8BitDo M30) give no signal, so hold a little longer.
2. Press the buttons that should act as **Cross, Circle, Square, Triangle, L1, R1, L2
   and R2**, in that order. Wait for the rumble after each press (without rumble,
   wait about half a second). A button can only be used once.
3. The eighth button saves the remap. To save sooner, press **Create**. To cancel,
   press **Options**, which also goes back to the normal layout.

- **Other buttons:** if you save early, they keep their normal function. If you assign
  all eight, any of L3, R3 and PS (and back buttons) you didn't use are turned off.
- **Can't be remapped:** sticks, D-pad, Create and Options. In mode 6, L2/R2 always
  move the flipper axis, and other buttons can't move it.
- **Changing modes** keeps the remap. Modes 1-4 have their own layouts (such as Square
  = button 2), and an early save keeps the one from the mode you saved in, so cancel or
  redo the remap after changing modes.

**Rapid-fire:** hold **Create + Square** for 2 s, then let go. Each press of a button
changes its rate: 30, 20, 15, 12, 10, 7.5 Hz, then off. Wait for the rumble after each
press. Press **Create** to finish. The game still sees your presses. Cancelling a remap
also clears the rates. As with an early save, set them in the mode you'll use.

With two controllers, only the one that opened the setup can use it, but the result
applies to both. If it disconnects, the setup closes and an unfinished remap is
cancelled.

**Swap L1/R1 with L2/R2:** hold **Options + D-pad Up** for about 0.7 s. Repeat to swap
back. This is saved to flash. In mode 6, L2/R2 become on/off instead of analog.

For permanent layouts, edit `profiles.h` and rebuild.

## LED

Slow blink means it's waiting for a controller. Solid means a controller is
connected. N quick flashes means mode N was selected.
