# Solitaire

Draw-one Klondike for CP/M on an 80×30 VT100 terminal. The game uses
[DXSVC](../../COMMON/DXSVC.C) to seed the shuffle and time the Escape key.
The shuffle uses the stopwatch when the random service is unavailable, as
in the VS Code interactive CP/M emulator.

The tableau fans the cards, exposing the rank and suit of each face-up card.
The bottom card of each column and the top cards of stock, waste, and
foundations are drawn in full. Borders and back markings use the VT100 DEC
Special Graphics character set. Hearts and diamonds have red faces, clubs
and spades have black faces, and light lettering keeps the ranks readable.
Face-down cards have muted sage backs. Cyan borders mark the selected card
or run. Terminals with basic ANSI colors use the corresponding palette colors.

Build the four foundations from ace to king in suit. On the tableau, build
down by alternating red and black. You can move a face-up run as a unit, and
only a king or a run headed by a king can fill an empty column. Moving the
last face-up card exposes the card below it. You may recycle the waste as
often as needed, and move the top card of a foundation back onto a legal
tableau pile.

Completing all four foundations fans out the four kings and opens the victory
panel. Press `N` for a new deal, `U` to undo the winning move, or `Q` to quit.

| Key | Action |
| --- | --- |
| `1`–`7`, `W`, `A` | Focus a tableau column, the waste, or cycle through the foundations |
| Left / Right | Move across the tableau or across the stock, waste, and foundations |
| Up / Down | Select a card within a tableau run. Press Up above the top face-up card to reach the upper piles, or Down from an upper pile to return to the tableau |
| Space / Return | Pick up or place a card or run. With the stock focused, draw or recycle |
| `F` | Send the selected or picked-up card to its foundation |
| `D` | Draw one card, or recycle the waste when the stock is empty |
| `T` | Show a tip and focus the exact card or run to pick up. Press Space, select the outlined destination, then press Space again. A draw tip focuses the stock |
| `U` | Undo a move, draw, or recycle. Press it again to step back through up to 16 actions |
| Esc | Cancel the selection and clear the tip |
| `N` | Start a new deal |
| `Q` / Ctrl-C | Quit |

For example, to move the waste card onto column 4, press `W`, Space, `4`,
then Space. Tips favor exposing face-down cards and advancing the
foundations when those cards are unlikely to be needed on the tableau. For
setup moves, tips check for new follow-up opportunities using face-up cards.
The draw hint gives more weight to a playable card at the top of the stock.
Tips check the resulting position against the deal's history, including stock
and waste order. Shifting an entire stack to another empty column counts as
the same position. Undo keeps the history so the next tip can suggest an
alternative. When the game finds no new move, you can backtrack or play any
legal move yourself. The history holds 1,024 positions and resets on a new deal.
An actionable tip releases any card you were holding and marks its source
with `>` and its destination with `[`.

At the start of a deal, press Up from column 1 to focus the stock and Space
to draw. Move Right from the stock to the waste and foundations. When carrying
a card or run, Up moves directly from the tableau to the upper piles.

## Build

Set `DCC_DIR` and `NTVCM_DIR` to the toolchain directories and run
`dccmake` here. The executable is `build/SOLITAIR.COM`. Run `SOLITAIR` in
the interactive CP/M emulator or on hardware with ROMLESS-SVC/1 timers.

Run the gameplay and tip regression tests from this directory with a host C compiler:

```sh
cc -std=c11 -Wall -Wextra -Werror -I ../../COMMON tests/tip_history.c -o /tmp/solitair-tip-history
/tmp/solitair-tip-history
```
