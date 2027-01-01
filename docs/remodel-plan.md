# Meshlyn remodel plan

The remodel of [Tailscale-SSH](https://github.com/franc417/Tailscale-SSH) on the [tailremote](https://github.com/LewisOrton/tailremote) engine. Written 2026-12-29.

## Verdict

Keep building on Meshlyn and its built-in engine. One program and a browser page replace Sunshine, Moonlight and a separate video app.

Three things only Tailscale-SSH has must come across: SSH, the account check and guest access.

Access control comes first, because any device on the tailnet currently gets full control of the desktop. After that, one permanent address can serve the phone and a laptop without Tailscale.

## How tailremote works

A native program on the desktop captures the screen and sends it straight to a browser, with no cloud server in between.

- **Host:** C, for Linux, macOS and Windows. Meshlyn imported the Linux one.
- **Video and sound:** its own small WebRTC engine, TailRTC, with hardware H.265/H.264, a software fallback and Opus.
- **Reaching it:** `tailscale serve` gives an HTTPS address. A token mode covers a plain LAN.
- **Web client:** a page that installs as an app.
- **Desktop app:** status, QR code, link, the other devices (connect and wake), launch at login.
- **Also:** keyboard and mouse, clipboard, file drop, virtual displays, Wake-on-LAN, in-app updates.

## How Tailscale-SSH works

- **`mesh`:** lists tailnet devices live, shows which answer SSH and connects with one key. Handles several Tailscale accounts.
- **`meshd`:** installs the input agent and Sunshine and keeps them running.
- **Android app:** keyboard and trackpad over its own encrypted channel, video through Moonlight's engine.
- **`meshd share`:** shows a web app or the screen in someone else's browser through Tailscale Funnel, after approval.
- **Mesh Phone:** a Linux desktop running on the phone itself.

## Side by side

| | Tailscale-SSH | Meshlyn (start of the remodel) |
| --- | --- | --- |
| Desktop video | Sunshine and Moonlight | Built in |
| Phone client | Android app | Web page with the same keyboard |
| Device list and SSH | Yes | Device list, no SSH |
| Several Tailscale accounts | Yes | No |
| Who gets in | Devices on the same Tailscale account | Any device on the tailnet |
| Laptop without Tailscale | Temporary share link | No |
| Languages | Python, Kotlin | C, JavaScript |

## Problems to fix

In the code:

1. **No owner check.** Any tailnet device gets the screen, keyboard and file drop. `SECURITY.md` rules this out.
2. **Updates point at TailRemote.** The updater would replace Meshlyn with the original.
3. **TailRemote branding** on the program and screens.
4. **Clutter:** a compiled `__pycache__` file is committed and `.gitignore` does not cover it.

Missing from the earlier design discussion:

- The feature map skips `tailscale_ssh.py`, `meshd.py`, `meshshare.py`, `meshqr.py`, `meshws.py` and `meshbench.py`.
- Who is allowed in, and with which rights, was not designed.
- Updates were not covered.
- There are two input protocols. Keep tailremote's, with the old safety rules: release keys on disconnect and block console shortcuts.
- The discussion kept Sunshine. The repository has moved to the built-in engine, and this plan follows it.

## Target architecture

One program runs on the desktop, and one web app serves every screen.

```mermaid
flowchart LR
  phone["Phone on your tailnet"] -->|"direct over Tailscale, WebRTC"| access
  laptop["Laptop without Tailscale"] --> funnel["Tailscale Funnel"] -->|"sign-in first"| access
  subgraph desktop["Your desktop"]
    access["Access: owner check or sign-in"] --> host["Meshlyn host"]
  end
  phone -.->|"approves the sign-in"| access
```

| Part | What it does | State at the start |
| --- | --- | --- |
| Host | Screen, sound, input, clipboard, files | Exists |
| Access | Checks who is asking, signs in, grants view or control, keeps a log | New |
| Web app | Phone and browser screens, keyboard, trackpad | Exists, needs restyle |
| Devices | Device list, plus SSH from `mesh` | List exists, SSH to add |
| Terminal | A shell without streaming the desktop, as in Termux | New |
| Desktop app | Status, QR code, link, devices, launch at login | Exists, needs restyle |

## One link for the phone and any laptop

One address everywhere: `https://<desktop>.<tailnet>.ts.net:8443`. The phone connects directly over Tailscale. A laptop without Tailscale arrives through Tailscale Funnel and must sign in.

To make the link permanent:

- [Disable key expiry](https://tailscale.com/docs/features/access-control/key-expiry) for the desktop in the Tailscale admin console.
- Keep the machine name and tailnet name unchanged.
- Serve on a port [Funnel allows](https://tailscale.com/docs/features/tailscale-funnel) (443, 8443 or 10000).
- Start the host with the desktop session and keep the desktop from sleeping.

On a laptop without Tailscale:

1. Open the link and see a short code.
2. The phone shows the same code; tap Approve.
3. The session ends after 12 hours or when ended.

Risks: the address is [listed in public certificate logs](https://tailscale.com/docs/how-to/set-up-https-certificates), so sign-in is the only lock. A borrowed laptop can see whatever is typed on it. Funnel has bandwidth limits that Tailscale does not publish.

## Look and feel

The phone view and the desktop app are as minimal as possible and look like a finished product, not a demo.

- **Icons first.** A word appears only where an icon would be unclear. A long press or hover names the icon.
- **Small text, full-size targets.** Labels are about 12 px; anything tapped stays at least 44 px.
- **The desktop fills the screen.** Controls appear when asked for and hide by themselves.
- **One look everywhere.** One icon set, one typeface, one accent colour, dark by default.
- **Nothing demo-like.** No debug figures, sample data, emoji icons or explanatory paragraphs. Empty, loading and error states are designed. The name and icon are Meshlyn's.

This covers the phone viewer, the terminal, the desktop app with status and QR code (the "laptop app"), and the sign-in and approval screens.

The name is Meshlyn and the logo is a pixel `M_` in black and white, so it is never mistaken for Tailscale-SSH's `mesh` app.

## Terminal only

Open a shell without streaming the desktop, from the viewer's toolbar, the connection screen or a home-screen shortcut. Termux is the reference for the extra keys, the gestures and copy and paste. Only the computer's owner, over the private link, gets a shell.

## Setup

One command installs Meshlyn, starts it at login and publishes the link; it can check what is missing and remove everything again. Later, the desktop app should offer the same fixes with one tap.

## Phases

| Phase | Work | Done when |
| --- | --- | --- |
| 0. Safe base | Block upstream updates, permanent-link settings | The link and keyboard work daily |
| 1. Owner only | Check identity on every request, view or control rights, a log | Another account on the tailnet is refused |
| 2. One link | Sign-in with phone approval, Funnel, video through the link | A laptop without Tailscale controls the desktop; the phone still connects directly |
| 3. Interface | Icons, type and colours; phone view and desktop app; Meshlyn branding | Every screen follows Look and feel |
| 4. Devices and SSH | SSH from the device list, several accounts | SSH or a desktop opens from the app |
| 5. Retire the old path | Guest sharing in Meshlyn; no Sunshine or Moonlight | Tailscale-SSH is no longer needed |

## Progress

As of 2027-01-01, on the branch `feature/web-keyboard-trackpad`:

- **Built:** Meshlyn's own name, ports and logo; the original keyboard, gestures and trackpad behaviour; sound output choice; owner-only access with a log of shells; the terminal screen; the setup script.
- **Still open:** view or control rights (phase 1); the sign-in link for a laptop without Tailscale (phase 2); the restyled desktop app and one-tap fixes in it (phase 3); the device list and SSH to other computers (phase 4); guest sharing (phase 5).
- **Not yet tried on a real desktop:** screen capture, input and muting, and the setup script on Arch.
