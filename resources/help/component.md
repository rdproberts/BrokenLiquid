# Make a component

Open a board, then open the [Symbol Editor](command:electrical.symbol). A component links the
drawing you place in the circuit, the pads you solder to and a body for the 3D view.

## Try a dual amplifier

Use the D package in [TL07xx Low-Noise, FET-Input Operational Amplifiers](https://www.ti.com/lit/ds/symlink/tl072.pdf),
revision W. Table 4-3 on page 5 covers the TL072. Check the package suffix before you start.

1. Set Name and Title to **TL072D** and leave Prefix as **U**. Use a fresh name if you already have one.
2. Choose **From pin table**, paste the lines below and check the column headings. Accept the table.

```text
Number,Name,Kind
1,1OUT,output
2,1IN-,input
3,1IN+,input
4,VCC-,power-input
5,2IN+,input
6,2IN-,input
7,2OUT,output
8,VCC+,power-input
```

3. Check both styles. Output 1 is on pin 1 and output 2 on pin 7. The supply pins are 4 and 8.
4. Choose **Make component** under Symbol check, then **SOIC-8**. Confirm 1.27 mm pitch, a
   3.81 to 3.98 mm body width and the pin 1 end against outline D0008A. Compare the lands too.
   The normal solder allowance gives longer pads than the example on the next sheet.
5. Enter the data sheet link and **Save**. In **Place Component** search for TL072D. Check
   the footprint from above and the 3D body before placing it. Saving alone does not change a board.

**Preview.** The shortcut matches pad numbers directly. It cannot infer a different pin order,
shared pads or whether another package with eight leads fits. For other geometry use Footprint
Editor and check its dimensions. A component marked as unbuilt still needs a physical check.

## Use a model of your own

A connector drawn as a part, or a STEP file from its maker, can be the body of a component and give it its pads.

1. Open [Footprint Editor](command:board.footprint) and choose **From model** under Body.
2. Take one of the rows it found, or click the pin ends that go to the board. Mark a locating peg as **Peg**.
   Pins that go through the board get plated holes with some room round their thickest part, flat ends get
   surface pads and pegs holes without copper.
3. Compare the hole and pad sizes with the data sheet. Below the drawing stands how much room each pin has.

With pads that are there already, **Fit model to pads** puts the model on two of them and checks the rest.
**Review changes** says what moved when the part has been changed since. Pads you edited yourself stay where they are.
**Save component** keeps the symbol, the pads and a copy of the model in your own library.

**Preview.** Only pins with a flat round or rectangular end are found.

## Check a library, and follow its corrections

A board keeps its own copies of its components, so a correction in the library changes no board by itself.
Open [Library Review](command:board.libraryReview).

- **Check Library** looks for pins without pads, pads that are too close, bodies beside their footprint,
  missing files and more, in a library, a folder or the board. **Go to** opens the editor for what it found.
- **Update from Library** shows each component that is different now, old and new beside each other, with the
  pins that would leave their wire, the pads that would move and the tracks that would miss them.
  Tick what you want and apply it. Parts on the layout follow with
  [Update from Schematic](command:board.update).
- **Save to Library** puts a copy from the board into a library. It asks before it replaces a different one.

For a shared folder, `blcli check-library <folder>` gives exit code 1 when it finds something.

## In a script

This uses the same pin list and starter dimensions. Use a new name when experimenting.
Saving again under an existing component name replaces that entry.

```python
import brokenliquid as bl

pins = [("1", "1OUT", "output"), ("2", "1IN-", "input"), ("3", "1IN+", "input"),
        ("4", "VCC-", "power-input"), ("5", "2IN+", "input"), ("6", "2IN-", "input"),
        ("7", "2OUT", "output"), ("8", "VCC+", "power-input")]
symbol = bl.symbol_from_pins("TL072D", pins)
item = bl.LibraryPart("TL072D", symbol=symbol, value="TL072D",
                      data_sheet="https://www.ti.com/lit/ds/symlink/tl072.pdf")
item.add_footprint(package="SOIC-8")
if not item.problems:
    item.save()
else:
    print(item.problems)
```

For a connector, keep the order on the mating face separate from the top view of the
board. Use `bl.Footprint` for individual contacts, and set `item.electrical` with the series,
part number and matching housing before saving. Check every tail against its hole.
