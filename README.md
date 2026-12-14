# Your place from space

The day's satellite picture of where you are, in true colour, on an M5Stack CoreS3. Step back through the days to watch smoke, floods, snow or crops change, or zoom out to see the weather around you.

![Today at 240 km across, and yesterday at 1,920 km](docs/screens.png)

## What it does

- **The picture** is centred on your location, marked with a red cross. The top bar gives the date and how wide the view is.
- **< and >** step back and forward a day. When it starts, it shows today if today's pictures are in, and yesterday's if not.
- **- and +** zoom out and in: 60 km across up to 1,920 km.
- **Best** picks a satellite for you. Tap it to choose NOAA-21, NOAA-20 or Aqua instead.
- **Set** opens Setup.

Below the picture it says which satellite took it and how much of the view it covers. Each satellite photographs a strip of the Earth as it passes, and a strip can miss you, leaving black.

## Setup

The first time it starts, the board opens its own Wi-Fi network, `From-Space`. Scan the QR code on the screen or join it from your phone. Your phone shows the setup page as "Sign in to network". Fill in:

- your Wi-Fi;
- the latitude and longitude to show (2 decimal places is plenty);
- your time zone, for the date.

Leave the location blank and the board guesses it from your internet address. Everything stays on the board.

If the board already knows a Wi-Fi network (from another app on the same Launcher), it joins it straight away and guesses the location.

## How it works

Three satellites pass over each day in the early afternoon, local time: NOAA-20 and NOAA-21, with the VIIRS camera (375 m a pixel), and Aqua, with MODIS (250 m). NASA's [Global Imagery Browse Services](https://www.earthdata.nasa.gov/gibs) (GIBS) put their true colour pictures online within a few hours, as a map of the whole Earth for each day.

GIBS can cut out any area at any size (a WMS GetMap request), so the board asks for exactly the 240 x 240 pixels the screen shows, a JPEG of 5 to 40 KB. It tries NOAA-21, then NOAA-20, then Aqua, and keeps whichever covers most of the view, stopping as soon as one covers it all. It works out the area from your location and the zoom, allowing for degrees of longitude getting narrower away from the equator, so the picture isn't stretched.

GIBS answers HTTP/1.1 requests in chunks, so the board asks in HTTP/1.0 to get the plain picture.

Two other satellites GIBS lists, Terra and Suomi NPP, gave blank pictures for December 2026, so the app doesn't use them.

## The pictures

NASA's Earth science data have no restrictions on use, and NASA asks to be acknowledged: imagery from NASA's Global Imagery Browse Services (GIBS), part of NASA's Earth Science Data and Information System (ESDIS). The app shows "NASA GIBS" under the picture. Each board fetches its own copy, and this repository holds only code, apart from the screenshots above.

## Checking it

Over USB serial, `stats` prints the location, date, zoom and satellite, `shot` sends the screen (`python3 tools/screenshot.py /dev/cu.usbmodem1101 out.png`), and `tap X Y` touches it.

## Build

```bash
cd firmware
pio run -t upload
```

It is built to fit a 1.375 MB [Launcher](https://github.com/bmorcelli/Launcher) slot, and the build fails if it doesn't.

## Credits

- Pictures: [NASA GIBS](https://www.earthdata.nasa.gov/gibs), part of NASA's Earth Science Data and Information System (ESDIS).
- Location guess: [ip-api.com](https://ip-api.com).
- Setup page: [WiFiManager](https://github.com/tzapu/WiFiManager).

## Licence

MIT
