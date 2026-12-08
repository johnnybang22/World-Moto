# MX Apex stores, items and inventory (plan)

PRODUCTION, 2026-11-12. No code yet. Johnny (11-11 23:15): "we can build out stores and add a few objects to buy. or placeholders for them,
parts are going to be dependent on how i build bikes to bolt on pipes and bars" ... "items will be acquired and be brought along in the
vehicles or you have to go home to change, garage will slowly fill up with bikes". Written to the multiplayer rule (Docs/MULTIPLAYER.md
section 0): everything here is server-authoritative, keyed by player id. Single player is a 1-player listen server, so it is one code path.

## 1. Who does what

| Piece | Owner |
|---|---|
| Catalogue, inventory, wallet, the shop screen, the swap rule | PRODUCTION |
| A counter (an interact point) inside each of the 12 parts shops, with positions in a data file | ROADS/TOWN |
| Cargo in the truck / van: what is loaded, capacity, unloading at home | DRIVE |
| Fitting parts to a bike: sockets for pipes / bars, tyre and graphics swaps, once Johnny builds the bikes | VEHICLES |
| Gear on the rider (helmet, jersey, pants, boots, gloves, goggles) | METAHUMAN |
| The rider and garage screens, in the same screen format as the shop | PRODUCTION (next plan) |

## 2. Data

- **Catalogue:** `Data/Store/catalogue.json` (runtime data in Data/, COORD's 11-11 rule; the placeholder catalogue ships first).
  Each item has an id, name, category, price, `fits` (bike ids or "any"), the shops that stock it, and a placeholder mesh / icon path.
- **Categories:** exhaust, bars, tyres, graphics kit, helmet, jersey, pants, boots, gloves, goggles, bike.
- **Placeholder catalogue:** about 24 items, with prices scaled to the race pay (a win is $5,000). A pipe is $900-1,400, bars $180,
  tyres $160 each, a graphics kit $250, helmets $300-700, and a bike $7,500-11,000. Real parts replace them as Johnny builds them.
- **Inventory (per player, on the server, saved in `FMXPlayerProfile`):** `FMXItem { InstanceId (GUID), ItemId, Where, Condition }`.
  `Where` is one of:
  - `Home`;
  - `Vehicle:<vehicle id>` (in your truck / van);
  - `Fitted:<bike instance id>` (on a bike);
  - `Worn` (on the rider).
- An owned bike is itself an item; `Where = Home` means it is parked in a home garage slot.

## 3. Buying

- **At a shop:** walk up to its counter (`AMXShopCounter`, an `IMXInteractable`, so the "press to use" prompt works as it does at the
  mansion sign). That opens the shop screen with that shop's stock.
- **The purchase:** a server request. The server checks that the item is stocked there, that you are at the counter and that you can
  afford it, then takes the money and adds the item.
- **Where the item goes:**
  - into your truck / van if it is parked within 30 m of the shop and has room (DRIVE's capacity);
  - otherwise it is delivered home. Option: the delivery could be one of DRIVE's delivery jobs for another player, later.
- **Phone:** a Shop tab for browsing (stock, prices, what you own) with no buying from the phone at first; you go to the store, as Johnny
  describes. Online orders delivered home are a possible later step.

## 4. The swap rule (Johnny's, Docs/MULTIPLAYER.md section 9)

- **Fit, remove, wear or change:** a server request, accepted only when you are in your own home zone, or within 5 m of your own truck /
  van with the item loaded in it. Anywhere else the screen shows the item greyed out with "at home or in your truck".
- **Loading and unloading the truck:** at home (DRIVE's cargo screen, using the same list format).
- **The garage:** owned bikes fill the home garage slots (8 shown, the rest in the garage screen's list). The bike you ride out on is the
  one you picked there.

## 5. The shop screen (the shared screen format)

- **Layout:** categories on the left, items in the middle (name, price, "owned" mark, "fits your bike" mark), and a preview + details on
  the right (a placeholder mesh turntable, or an icon).
- **Buttons:**
  - A = Buy;
  - X = Buy and fit, only where the swap rule allows;
  - B = Back.
- **Input:** pad and keyboard, as on the phone. The bike is blocked while the screen is open; it never opens in a race.
- **Built with:** Slate, like the phone (no new UI plugin). One widget class serves shop / garage / rider / cargo with different data, so
  the screens look and work the same.

## 6. Order of work (each default ON with a GAME row 'Shops' to switch back)

1. **Wallet to the player state** (Docs/MULTIPLAYER.md stage 0): `UMXWalletComponent` on `APlayerState`, with changes made only on the
   server. The behaviour and console commands stay as today, and `p10_money.py` must still pass.
2. **Inventory:** `UMXInventoryComponent` on the player state; `FMXPlayerProfile` saves it.
3. **Catalogue and shops:** the catalogue file, `AMXShopCounter` at ROADS/TOWN's counter points, and the shop screen.
4. **Swap rule and garage:** the swap rule, home-garage slots for owned bikes, and DRIVE's cargo hook.
5. **Fitting:** VEHICLES and METAHUMAN fit parts and gear for real once the bikes and gear exist; until then, fitting only records it.

**Check:** a -game script (buy at a counter, the item goes to the truck / home, try to fit away from home -> refused, fit at home -> ok,
save -> reload -> same inventory), and the cost (a shop screen open < 0.2 ms; the inventory is data only).
