# Mätningarna före kodekstegen

Dessa filer är batteriet som det stod innan DaVinci och Argus fanns och
innan hzcm sattes tillbaka som sondkandidat. Raden `nvz liten` i dem
beskriver en packare som inte längre levereras: läge `small` nådde då bara
hzcm.

De ligger kvar för att siffrorna i den publicerade rapporten och på
hemsidan kom härifrån, och ett tal utan sin mätning är inget tal. De ska
inte blandas med den nya körningen — `results/<korpus>.json` är den som
gäller.

Korpusen är inte heller densamma: `logg` byggdes om 2026-12-18 och gick
från 32 till 36 filer (1014,1 -> 1039,6 MiB), eftersom den hårdlänkar in i
ett levande träd. `rabyte` skiljer därför mellan de gamla och de nya
filerna, och det är korpusen som ändrats, inte packaren.
