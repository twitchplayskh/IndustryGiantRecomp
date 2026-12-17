# Technical notes

## The game

Industry Giant (1997) is an MFC program that draws with GDI into 8-bit palettised DIB sections
and blits them to its windows. The Steam release adds a 2018 compatibility update: a second
code section (`0x5F4000`) and data section (`0x60A000`), about 260 calls patched into the
game, and its own import table (KERNEL32, USER32, GDI32, gdiplus) at `[0x60B2C0]`. It does most
of the blitting, boxes the main menu to 4:3, plays `music\TrackNN.wav` instead of CD audio and
shows the tutorial pictures through GDI+. The lifter reads that extra import table
(`lifter/game.py`, `EXTRA_IMPORT_DESC_PTRS`) and lifts the update's code like the game's.

## Display layer (`runtime/display.c`)

The game sizes everything from `GetSystemMetrics(SM_CXSCREEN/SM_CYSCREEN)`, read once at
startup (`0x549F60`), and refuses anything above 3840x2160.

- The process is per-monitor DPI aware, so the monitor's real pixels are used.
- `GetSystemMetrics` reports a virtual screen V: 1080 tall in the monitor's shape by default.
  The scale is s = monitor height / V height.
- Positions and sizes the game sets (`CreateWindowExA`, `MoveWindow`, `SetWindowPos`,
  `SetCursorPos`, `ClipCursor`, `InvalidateRect`, `ScrollWindow(Ex)`) are multiplied by s;
  the ones it reads (`GetWindowRect`, `GetClientRect`, `GetCursorPos`, `GetMessagePos`,
  `BeginPaint`'s paint rectangle, `ScreenToClient`, `ClientToScreen`, `MapWindowPoints`)
  are divided by s.
- Mouse, size and move messages are converted where every guest callback starts
  (`rt_guest_callback` → `disp_callback_args`).
- Every DC of a game window (`GetDC`, `GetWindowDC`, `BeginPaint`) gets a world transform
  scaling by s, so all GDI drawing lands enlarged.
- Windows' own controls (the name box) get a copy of their font enlarged by s.
- At a scale that is not a whole number, `BitBlt` and `StretchDIBits` to a game window are
  done by the runtime: the source rectangle (plus a one-pixel margin) is copied to a 32-bit
  buffer and scaled with sharp bilinear (texel position t, f = clamp((frac(t) - 0.5) * s + 0.5))
  in SSE2 on several threads, then copied to the window with the transform switched off.
- The cursor is confined to the game's monitor while a window of the game is in front
  (`PeekMessageA` / `GetMessageA`), and released otherwise.

## Fixes (`runtime/fixes.c`)

- `0x54E800`, the shop window's handler for a choice in "Choose product", stores the product
  and hides the chooser, relying on Windows to repaint the part of the shop page it covered.
  Since Windows Vista each window keeps its own image, so nothing was repainted. The page is
  now redrawn after the choice.

## Testing aids (environment variables)

`RECOMP_TRACE=1` logs every API call; `RECOMP_TRACEAPI=Name1,Name2` only those;
`RECOMP_TRACEKEY=1` makes F12 switch the API trace on and off; `RECOMP_RES=WxH` forces a game
screen size; `RECOMP_SCALING=nearest|sharp`; `RECOMP_SCALESTATS=1` logs the scaler's time;
`RECOMP_LOCKCURSOR=0`; `RECOMP_FIXLOG=1` logs when a fix acts. Logs go to `recomp_parent.log`
next to the exe.
