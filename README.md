# Unjam

Scan with the printer you own. One app for every brand: Unjam finds the printer on your network, scans to one PDF and
tells you which ink runs low. You need no account and no subscription, and your pages stay on your device.

![Unjam on a phone: the printer and its ink, a scan that runs, and two scanned pages](docs/phone.png)

> **Early version.** I tested it against a pretend printer that answers with the replies of real models from HP,
> Kyocera and Xerox. If you try it with yours, [tell me how it went](../../issues), and name the model.

## What it does

- Finds printers and scanners on your network, or takes an address that you type.
- Scans from the glass or the feeder, several pages in a row, and saves them as one PDF.
- Shows the ink or toner that the printer reports.
- Prints a photo through the print dialog of your system.
- Runs on macOS, Windows, Linux, iPhone, iPad and Android. The Mac version packs into 5 MB.

I have built the Windows version but not run it yet.

Your printer has to speak eSCL (AirScan) for scans and IPP (AirPrint) for ink. Many network printers do.
Unjam does not see a printer that has only a USB cable, or one that takes scans over HTTPS alone.

![Unjam on a computer](docs/desktop.png)

## From a terminal or an AI agent

On a computer, the app also takes commands. The window shows each step:

```sh
unjam --tools
unjam --call find_printers
unjam --call list_printers
unjam --call use_printer '{"address": "192.168.1.20"}'
unjam --call scan
unjam --call status
unjam --call save_pdf '{"path": "/Users/ana/Desktop/contract.pdf"}'
```

`unjam --mcp` is an MCP server with the same tools.

## Build it

Unjam is written in [Kestrel](https://github.com/GeronimoCastano/kestrel) with
[Kestrel UI](https://github.com/GeronimoCastano/kestrel-ui). It needs both from their `main` branch, newer than
the last release. Install the [libraries that Kestrel UI needs](https://geronimocastano.github.io/kestrel-ui/reference/build/),
then clone the three projects side by side:

```sh
git clone https://github.com/GeronimoCastano/kestrel.git
git clone https://github.com/GeronimoCastano/kestrel-ui.git
git clone https://github.com/GeronimoCastano/unjam.git
cargo build --release --manifest-path kestrel/Cargo.toml
cd kestrel-ui
make engine
APP_TITLE=Unjam APP_PLIST=../unjam/unjam.plist \
    tools/package/app.sh macos ../unjam/main.kes unjam app.unjam ../unjam
```

Replace `macos` with `linux`, `windows`, `ios` or `android` for the others. The guide
[App stores](https://github.com/GeronimoCastano/kestrel-ui/blob/main/docs/site/guides/stores.md) covers the stores.

Run the tests from the `unjam` folder:

```sh
UI=../kestrel-ui
export KESTREL_LIBRARY_PATH=$UI
export LIBRARY_PATH=$UI/build/engine:$UI/build/yoga:$UI/build/third_party/quickjs:/opt/homebrew/lib
../kestrel/target/release/kestrel test .
```

## Where things are

| Folder | Holds |
|---|---|
| `app/` | The screens, and the tools for terminals and agents |
| `scanner/` | Search, eSCL, IPP and the PDF writer. `wire.c` holds the sockets |
| `devices/` | What three real printers say about themselves, for the tests |
| `tests/` | Tests with a pretend printer |

## Licence

MIT, see [LICENSE](LICENSE). The font [Gabarito](https://github.com/naipefoundry/gabarito) has the
[SIL Open Font License](fonts/OFL.txt). The files in `devices/` come from
[go-mfp](https://github.com/OpenPrinting/go-mfp) under the [BSD 2-Clause License](devices/LICENSE).
