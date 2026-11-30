# BVH Ray Tracer (C++)

Path tracer u C++-u, rađen prema knjizi *Ray Tracing: The Next Week* (Peter Shirley, Trevor David Black, Steve Hollasch). Projekat se fokusira na ubrzanje renderovanja pomoću **BVH** (Bounding Volume Hierarchy) strukture, a u grani `feature/std-thread` i na paralelizaciju pomoću ručnih niti (`std::thread`).

## Mogućnosti

**Kamera i uzorkovanje**
- Podesiva kamera (pozicija, smjer, vidno polje, omjer stranica)
- Antialiasing (više nasumičnih uzoraka po pikselu, `samples_per_pixel`)
- Defocus blur / dubinska oštrina

**Materijali**
- `lambertian` (difuzni)
- `metal` (refleksija, podesivi fuzz)
- `dielectric` (staklo, refrakcija)
- `diffuse_light` (izvor svjetlosti)
- `isotropic` (raspršenje u volumenima)

**Teksture**
- Jednobojna, šahovska (3D), slikovna (`stb_image`) i Perlin noise (turbulencija, mramor)

**Geometrija**
- Sfere (uključujući pokretne)
- Četverougao (`quad`) i kutije (`box`)
- Instance: `translate` i `rotate_y`
- Volumeni konstantne gustoće (`constant_medium`): dim i magla (u finalnoj sceni plava staklena sfera s maglom unutra; velika sfera magle oko cijele scene iz knjige je izbačena, vidi izvještaj za Checkpoint 3)

**Ubrzanje**
- `aabb` (axis-aligned bounding box, slab metoda)
- `bvh_node` (BVH stablo, podjela po najdužoj osi)
- Paralelno renderovanje na više niti (`std::thread`) sa četiri načina podjele posla (vidi [Paralelizacija](#paralelizacija-stdthread))

**Ostalo**
- Izlaz u **PPM** formatu
- Build sistem: **CMake**
- 9 ugrađenih scena (od jednostavnih sfera do Cornell boxa i finalne scene)

## Struktura projekta

```
Project/
├── CMakeLists.txt
├── src/              <- main.cc, animation.cc, interactive.cc i .h fajlovi (scenes.h: finalna scena, gl_display.h: GLFW prozor, parallel.h: zajednički raspoređivač niti)
│   └── external/     <- stb_image.h
├── images/           <- earthmap.jpg (tekstura)
└── output/           <- renderovane slike
```

## Build

Sve komande se pokreću iz foldera `Project/`.

**Windows (Visual Studio / MSVC):**

```
cmake -B build
cmake --build build --config Release
```

**Linux / macOS:**

```
cmake -B build/Release -DCMAKE_BUILD_TYPE=Release
cmake --build build/Release
```

`cmake -B ...` je potrebno ponoviti samo kad se mijenja `CMakeLists.txt`. Nakon izmjene koda dovoljna je druga komanda.

Preporučuje se **Release** build, koji je višestruko brži od Debug builda.

## Paralelizacija (`std::thread`)

### Zadatak

- Ručne niti za `raytracer` i `interactive`, s kodom iz `animation.cc` kao polaznom tačkom.
- Poređenje statičke podjele (svaka nit dobije unaprijed svoj blok redova) i dinamičke (atomski brojač), te redova i pločica (tiles).
- U `interactive`: renderovanje na radnim nitima dok glavna nit opslužuje GLFW prozor.

Svaki piksel se crta nezavisno, pa se slika može podijeliti na niti. `animation.cc` to već radi na jedan način: niti uzimaju sljedeći red preko atomskog brojača, a glavna nit samo drži GLFW prozor. Isti princip je prenesen na `raytracer` i `interactive`, i uporedene su četiri podjele:

| | Redovi | Pločice (tiles) |
|---|---|---|
| **Statički** | Svaka nit unaprijed dobije svoj pojas redova i ne uzima tuđi posao | Svaka nit unaprijed dobije svoju grupu pločica |
| **Dinamički** | Slobodna nit uzme sljedeći red s atomskog brojača | Slobodna nit uzme sljedeću pločicu |

Statička podjela je jednostavna, ali nit koja dobije lagani dio slike (prazna pozadina) završi i čeka, dok nit na staklu i magli još radi. Dinamička podjela taj ostatak daje ko god je slobodan. Pločice su manje od cijelog reda, pa jedan težak objekat ne veže cijelu širinu slike.

### Šta je urađeno

- Zajednički raspoređivač je u `Project/src/parallel.h`. Koriste ga `raytracer` i `interactive`.
- `std::rand()` nije bezbjedan iz više niti, pa svaka radna nit dobije svoj generator slučajnih brojeva. Scena se i dalje gradi starim generatorom, prije nego što se niti pokrenu.
- **`raytracer`:** bez novih opcija radi kao i prije (jedna nit, isti generator, PPM ide na stdout čim se redovi završe), pa mjerenja iz izvještaja ostaju uporediva. Nove opcije `--threads`, `--schedule` i `--tile` uključuju novi raspoređivač.
- **`interactive`:** stara sekvencijalna petlja više ne postoji. Radne niti crtaju, a glavna nit samo obrađuje prozor (miš, tastaturu i prikaz), kao u animaciji. Podrazumijevano se koriste sva jezgra i `dynamic-rows`. Prozor se i dalje osvježava dok prolaz traje. Pomjeranje kamere zaustavlja niti; već upisani uzorci ostaju i reprojektuju se.
- **`animation`:** nije mijenjan. Ima samo `--threads` (dinamički redovi); četiri imena podjele tu ne postoje.

### Mjerenje

Na računaru s 8 niti (160×160, 8 uzoraka, dubina 5, pločica 20):

| Podjela | Vrijeme |
|---|---|
| static-rows | 0,113 s |
| dynamic-rows | 0,075 s |
| static-tiles | 0,104 s |
| dynamic-tiles | 0,070 s |

Ista slika na jednoj niti trajala je oko 0,27–0,36 s. Dinamička podjela je brža od statičke, jer redovi kroz scenu nisu jednako skupi. Šum na slikama nije isti: svaka nit ima svoj niz slučajnih brojeva, pa se poredi vrijeme, ne piksel po piksel.

### Opcije podjele

`--schedule` prima `static-rows`, `dynamic-rows`, `static-tiles`, `dynamic-tiles` ili `compare`. `--threads 0` znači sva jezgra. `--tile` ima smisla samo za pločice i treba biti manji od slike (podrazumijevano 32). `--threads 1` nije isto što i `raytracer` bez opcija: i dalje ide kroz novi raspoređivač, samo s jednom niti.

## Pokretanje

Prvo napravi folder za izlaz (samo jednom):

```
mkdir output
```

Pokretanje (slika se preusmjerava u PPM datoteku):

**DIGRESIJA:** za sljedeće komande koristi **cmd** umjesto PowerShell-a. PowerShell drugačije čita `>` i zbog kodiranja pokvari PPM.

```
# Windows
build\Release\raytracer.exe > output\image.ppm

# Linux / macOS
./build/Release/raytracer > output/image.ppm
```

Tokom renderovanja se u terminalu ispisuje preostali broj redova (`Scanlines remaining`), a na kraju `Render time:`.

PPM se može otvoriti npr. u [ImageMagick](https://imagemagick.org/), GIMP-u, IrfanView-u ili online PPM vieweru.

### Sporo (jednonitno) mjerenje

`raytracer` bez ijedne opcije: jedna nit, finalna scena 400×400, 1000 uzoraka, dubina 20. Na ovakvoj sceni to je reda veličine par minuta.

```
build\Release\raytracer.exe > output\slow.ppm
```

### `raytracer` s nitima i podjelama

Iste dimenzije kao sporo mjerenje (400×400, 1000 uzoraka, dubina 20) dok se ne dodaju `--width`, `--spp` ili `--depth`.

```
build\Release\raytracer.exe --threads 0 --schedule static-rows > output\static-rows.ppm
build\Release\raytracer.exe --threads 0 --schedule dynamic-rows > output\dynamic-rows.ppm
build\Release\raytracer.exe --threads 0 --schedule static-tiles --tile 32 > output\static-tiles.ppm
build\Release\raytracer.exe --threads 0 --schedule dynamic-tiles --tile 32 > output\dynamic-tiles.ppm
```

Sve četiri podjele zaredom, plus jedan zagrijavajući prolaz koji se ne mjeri. PPM koji ostane je posljednji, `dynamic-tiles`. Ovo traje otprilike pet puta duže od sporog mjerenja.

```
build\Release\raytracer.exe --threads 0 --tile 32 --schedule compare > output\compare.ppm
```

Brza verzija za provjeru (160×160, 8 uzoraka, dubina 5, pločica 20):

```
build\Release\raytracer.exe --width 160 --spp 8 --depth 5 --threads 0 --tile 20 --schedule compare > output\compare.ppm
```

| Opcija | Značenje |
|---|---|
| `--scene N` | 0 finalna (podrazumijevano), 1 bouncing spheres, 2 checkered, 3 earth, 4 perlin, 5 quads, 6 simple light, 7 cornell box, 8 cornell smoke, 9 finalna u većem kvalitetu. `--width`, `--spp` i `--depth` mijenjaju samo finalnu scenu. |
| `--width W` | širina finalne scene |
| `--spp S` | uzorci po pikselu |
| `--depth D` | maksimalna dubina zrake |
| `--threads T` | broj niti; `0` = sva jezgra. Bez `--threads` i bez `--schedule` ostaje stara jedna nit. |
| `--schedule NAME` | `static-rows`, `dynamic-rows`, `static-tiles`, `dynamic-tiles`, `compare` |
| `--tile N` | stranica pločice u pikselima, samo za tiles (podrazumijevano 32) |

## Animacija (GLFW)

Pored `raytracer`-a, build pravi i program `animation`, koji snima **finalnu scenu iz više uglova**: kamera se kreće po zatvorenoj putanji oko scene (obilazi je sa svih strana, primiče se i udaljava, penje se i spušta), a za svaku poziciju kamere renderuje se jedan frejm. Kad se frejmovi puste jedan za drugim, izgleda kao da se kamera kreće kroz scenu.

- Scena i BVH se grade **jednom**, a zatim se za svaki frejm pomjeri samo kamera.
- Frejm se po defaultu renderuje na **jednoj niti** (sekvencijalno). Opcijom `--threads` se redovi slike dijele na više niti (dinamički redovi, atomski brojač).
- U **GLFW** prozoru se vidi kako se trenutni frejm iscrtava red po red.
- Svaki gotov frejm se snima kao `output/frames/frame_XXXX.png`.
- Kad su svi frejmovi gotovi, prozor ih **pušta u petlji** kao video. Posljednji frejm se nastavlja na prvi, pa petlja nema skoka.

**GLFW:** ako je instaliran na sistemu (npr. `brew install glfw`), CMake ga koristi; ako nije, CMake ga sam preuzme i izgradi pri prvom `cmake -B ...` (potreban je internet). Animacija se može isključiti sa `-DBUILD_ANIMATION=OFF`.

### Pokretanje animacije, korak po korak

**1. Izgradi program** (iz foldera `Project/`). Prvi `cmake -B ...` preuzima GLFW, pa treba internet. Poslije izmjene koda dovoljna je samo druga komanda.

```
# Linux / macOS
cmake -B build/Release -DCMAKE_BUILD_TYPE=Release
cmake --build build/Release

# Windows
cmake -B build
cmake --build build --config Release
```

**2. Pokreni animaciju**, takođe iz foldera `Project/` (inače se ne nađe tekstura `images/earthmap.jpg`):

```
# Linux / macOS
./build/Release/animation --frames 36 --width 200 --spp 20   # brzi pregled (~pola minute)
./build/Release/animation                                    # 72 frejma, 400x400, 1000 spp, dubina 20 (~2 h)

# Windows
build\Release\animation.exe --frames 36 --width 200 --spp 20
build\Release\animation.exe
```

Jednonitno i na svim jezgrima:

```
build\Release\animation.exe --frames 36 --width 200 --spp 20 --threads 1
build\Release\animation.exe --frames 36 --width 200 --spp 20 --threads 0
```

Otvori se prozor u kojem se frejmovi iscrtavaju jedan po jedan. Kad su svi gotovi, animacija se sama pušta u petlji. Frejmovi ostaju snimljeni u `Project/output/frames/`.

Opcije:

| Opcija | Značenje | Podrazumijevano |
|---|---|---|
| `--frames N` | broj frejmova za jedan krug kamere | 72 |
| `--width W` | širina = visina frejma u pikselima | 400 |
| `--spp S` | uzorci po pikselu | 1000 |
| `--depth D` | maksimalna dubina zrake | 20 |
| `--fps F` | brzina reprodukcije u prozoru | 24 |
| `--threads T` | broj niti (0 = sva jezgra) | 1 |
| `--out DIR` | folder za PNG frejmove | `output/frames` |
| `--no-window` | samo renderuje PNG frejmove, bez prozora | — |

Tasteri u prozoru tokom reprodukcije: `SPACE` pauza, `←`/`→` frejm nazad/naprijed, `↑`/`↓` brže/sporije, `ESC` ili `Q` izlaz. Zatvaranje prozora tokom renderovanja prekida rad (već snimljeni frejmovi ostaju).

Od frejmova se može napraviti video pomoću [ffmpeg](https://ffmpeg.org/):

```
ffmpeg -framerate 24 -i output/frames/frame_%04d.png -c:v libx264 -pix_fmt yuv420p output/animation.mp4
```

### Kvalitet animacije

Šum (zrnca na slici) dolazi od premalo uzoraka po pikselu. Finalna scena ima samo jedno malo svjetlo, pa većina zraka ne pogodi svjetlo i slika je zrnasta.

| Opcija | Šta radi | Uticaj na vrijeme |
|---|---|---|
| `--spp` | **najvažnija**: više uzoraka po pikselu daje manje šuma | linearno (2× spp = 2× vrijeme) |
| `--width` | veća rezolucija, oštrija slika | kvadratno (2× širina = 4× vrijeme) |
| `--depth` | više odbijanja, svjetlije staklo i sjene | malo |

Šum opada sa korijenom iz spp: 4× više uzoraka daje upola manje šuma.

Procjena trajanja za 72 frejma (Apple M5, 1 nit, scena bez velike sfere magle; preračunato iz izmjerenih ~110 s za jednu sliku 400×400 sa 1000 spp i dubinom 20):

| Komanda | Po frejmu | Ukupno |
|---|---|---|
| `--width 200 --spp 50` | ~1,4 s | ~2 min |
| `--width 400 --spp 50` | ~5,5 s | ~7 min |
| `--width 400 --spp 250` | ~28 s | ~33 min |
| podrazumijevano (`--width 400 --spp 1000 --depth 20`) | ~110 s | ~2,2 h |

Savjeti:

- **Probaj kvalitet na jednom frejmu** prije dugog rendera: `--frames 1` snimi samo `frame_0000.png`.
- **Manje frejmova skraćuje vrijeme:** `--frames 48 --fps 16` daje isti krug kamere za 2/3 vremena, ali je kretanje malo manje glatko.
- **Dugi render bez prozora:** dodaj `--no-window`. Frejmovi se snimaju jedan po jedan, pa se prekidom ne gube već gotovi.

**Napomena:** `animation`, `raytracer` (uz `--threads` i `--schedule`) i `interactive` koriste više niti, a svaka radna nit ima zaseban generator slučajnih brojeva. Pokretanje `raytracer`-a bez opcija i dalje je sekvencijalno s istim generatorom kao prije, pa mjerenja iz izvještaja ostaju uporediva.

## Interaktivni pregled s vremenskom akumulacijom (GLFW)

Program `interactive` prikazuje finalnu scenu u prozoru u kojem se kamera pomjera mišem ili tastaturom. Koristi **vremensku (progresivnu) akumulaciju** (temporal accumulation): svaki prolaz renderuje samo **1 uzorak po pikselu** i dodaje ga u bafer. Prozor prikazuje prosjek svih dosadašnjih prolaza, pa se slika pojavi nakon prvog prolaza i postepeno postaje čistija (šum opada kao 1/√N). Kad se kamera pomjeri, bafer se **ne briše cijeli**: stara slika se reprojektuje pomoću **motion vektora** (vidi ispod), a briše se samo onaj dio slike koji se previše pomjerio.

Program je **višenitni**: **radne niti** crtaju prolaz, a **glavna nit** samo opslužuje GLFW prozor (miš, tastaturu i prikaz). To je ista podjela kao u animaciji. Podrazumijevano se koriste sva jezgra i `dynamic-rows`; podjelu i broj niti biraju opcije `--threads`, `--schedule` i `--tile`. Svaka radna nit ima svoj generator slučajnih brojeva, a scena se gradi starim generatorom prije pokretanja niti, pa je geometrija scene ista kao na slikama iz izvještaja. Prozor se osvježava dok prolaz traje, pa reaguje i tokom renderovanja. Pomjeranje kamere zaustavlja niti; već upisani uzorci ostaju i reprojektuju se.

`interactive` bez opcija više nije spora jednonitna verzija: odmah uzme sva jezgra. Najbliže starom ponašanju je `--threads 1`.

Build je isti kao za animaciju (`cmake --build build/Release`). Pokretanje iz foldera `Project/`:

```
# Linux / macOS
./build/Release/interactive

# Windows
build\Release\interactive.exe
```

Program ne leti sam kroz scenu: stoji u mjestu dok mišem ili tastaturom ne okreneš kameru. Automatski prolazak kamere (uz `--frames`, `--width` i `--spp`) radi `animation`. Na 400×400 i dubini 20 jedan prolaz traje dugo, pa se pomjeraj vidi tek kad trenutne pločice ili redovi završe. Za isprobavanje su pogodnije manje vrijednosti:

```
build\Release\interactive.exe --threads 1 --width 200 --max-spp 40 --depth 8

build\Release\interactive.exe --threads 0 --schedule static-rows --width 200 --max-spp 40 --depth 8
build\Release\interactive.exe --threads 0 --schedule dynamic-rows --width 200 --max-spp 40 --depth 8
build\Release\interactive.exe --threads 0 --schedule static-tiles --tile 32 --width 200 --max-spp 40 --depth 8
build\Release\interactive.exe --threads 0 --schedule dynamic-tiles --tile 32 --width 200 --max-spp 40 --depth 8
```

`compare` prvo izmjeri jedan prolaz svake podjele u terminalu, pa otvori prozor na `dynamic-rows`:

```
build\Release\interactive.exe --threads 0 --tile 32 --schedule compare
```

Isto bez prozora, da se u terminalu dobiju sekunde (jedan uzorak po podjeli, pa akumulacija):

```
build\Release\interactive.exe --no-window --threads 0 --tile 32 --schedule compare
build\Release\interactive.exe --no-window --width 160 --depth 5 --max-spp 4 --threads 0 --tile 20 --schedule compare
```

| Kontrola | Akcija |
|---|---|
| prevlačenje mišem / strelice | kamera kruži oko scene |
| `W` / `S` ili scroll | primicanje / udaljavanje |
| `V` | prebacivanje između slike i prikaza motion vektora zadnjeg pomjeranja |
| `R` | povratak na početni pogled |
| `P` | snimi trenutnu sliku u `output/accumulated_<spp>spp_XX.png` |
| `ESC` ili `Q` | izlaz |

U naslovu prozora piše koliko uzoraka ima najmanje konvergiran piksel, koliko je vremena prošlo od zadnjeg potpunog brisanja i koliko kvadranata (od 4) je zadržalo historiju pri zadnjem pomjeranju. Kad se dostigne `--max-spp`, renderovanje stane i program čeka sljedeći pokret.

| Opcija | Značenje | Podrazumijevano |
|---|---|---|
| `--threads T` | broj radnih niti; `0` = sva jezgra. Glavna nit ne crta, samo drži prozor. | 0 |
| `--schedule NAME` | `static-rows`, `dynamic-rows`, `static-tiles`, `dynamic-tiles`, `compare` | `dynamic-rows` |
| `--tile N` | stranica pločice u pikselima (samo za tiles; manja od slike) | 32 |
| `--width W` | širina = visina slike | 400 |
| `--depth D` | maksimalna dubina zrake | 20 |
| `--max-spp N` | zaustavi akumulaciju na N uzoraka | 1000 |
| `--clamp C` | ograniči svjetlinu svakog uzorka na C (vidi ispod) | 0 (isključeno) |
| `--keep-motion PX` | kvadrant čiji je prosječni motion vektor najviše PX piksela zadržava historiju | 3 |
| `--move-history N` | kvadrant koji se pomjerio više od praga zadrži reprojektovanu sliku s težinom samo N uzoraka, pa je novi uzorci postepeno zamijene (0 = obriši kvadrant) | 32 |
| `--history-cap N` | iz historije zadrži najviše N uzoraka po pikselu, pa novi uzorci brže zamijene stare | 0 (sve) |
| `--no-reproject` | briši cijeli bafer pri svakom pomjeranju (staro ponašanje, za poređenje) | — |
| `--no-window` | bez prozora: akumulira do `--max-spp` s početnog pogleda, ispiše vremena, snimi PNG i izađe | — |
| `--move-test DEG` | uz `--no-window`: nakon akumulacije okreni kameru za DEG stepeni, reprojektuj, ispiši pomak po kvadrantima i snimi slike | — |
| `--after-spp K` | uz `--move-test`: nakon reprojekcije doda još K uzoraka | — |
| `--seed N` | seed uzoraka; geometrija scene ostaje ista | — |
| `--out DIR` | folder za snimljene slike | `output` |

### Reprojekcija pomoću motion vektora i odluka po kvadrantima

Za svaki piksel se pamti mali **G-buffer**: pozicija u svijetu prve površine koju pogodi zraka kroz centar piksela. Kad se kamera pomjeri:

1. Za svaki piksel **novog** pogleda ispali se jedna primarna zraka (bez odbijanja) i dobije pozicija P.
2. P se projektuje u **stari** pogled. Razlika nove i stare pozicije piksela je **motion vektor** tog piksela.
3. Stara akumulirana boja i broj uzoraka uzimaju se bilinearno sa stare pozicije, ali samo od susjeda koji su vidjeli istu površinu (G-buffer pozicije bliže od 1,5 % udaljenosti od kamere). Ako takvog susjeda nema, to je **disokluzija** (površina ranije nije bila vidljiva) ili je piksel došao izvan stare slike, pa kreće od nule.
4. Slika se dijeli na **4 kvadranta**. Za svaki se računa prosječna dužina motion vektora (samo pikseli koji vide površinu: pozadina je jednobojna, pa je njena historija uvijek tačna). Ako je pomak mali (≤ `--keep-motion`), kvadrant **zadržava** reprojektovanu sliku. Ako je veći, kvadrant se **ne briše**, nego zadrži reprojektovanu sliku s težinom samo 32 uzorka (`--move-history`), pa je novi uzorci postepeno zamijene i greške reprojekcije nestanu. Vrijednost 32 je izabrana mjerenjem: težina 8 je u prvim uzorcima davala veću grešku, a puna historija nakon 512 uzoraka ostavlja veću grešku od brisanja (vidi izvještaj za Checkpoint 4). Od nule kreću samo pikseli bez historije (crni rubovi). Sljedeći prolazi troše uzorke samo na piksele koji ih još trebaju (piksel s `--max-spp` uzoraka se preskače).

Reprojekcija je za 400×400 oko 21–31 ms na Apple M5 (160 000 primarnih zraka), dok je jedan prolaz s dubinom 20 oko 130 ms (mjereno na jednoj niti). Mjerenje s `--move-test` nakon 100 spp:

| okret kamere | gore lijevo | gore desno | dolje lijevo | dolje desno |
|---|---|---|---|---|
| 0,5° | 1,34 px | 1,92 px | 0,99 px | 1,28 px |
| 1° | 2,68 px | 3,85 px | 1,99 px | 2,57 px |
| 3° | 8,16 px | 11,64 px | 5,86 px | 7,82 px |

Historija se pronađe za 98–100 % piksela pri okretu od 1°, a za 92–100 % pri okretu od 3°. S pragom od 3 px okret od 1° samo gornjem desnom kvadrantu spusti težinu na 32 uzorka, a ostala tri zadržavaju svojih 100 spp. Prevlačenje mišem okreće kameru za 0,3° po pikselu pomjeraja miša, pa samo vrlo polagano prevlačenje ostaje ispod praga. Zato se kvadrant koji je prešao prag ne briše: u prvoj verziji, koja je takve kvadrante brisala, pri običnom pomjeranju kamere čitava slika se renderovala ispočetka.

```
./build/Release/interactive --no-window --max-spp 100 --move-test 1
```

Reprojekcija je tačna za difuzne površine. Kod metala i stakla boja zavisi od smjera gledanja, pa zadržana historija tu nije sasvim tačna. Zato postoji `--history-cap` koji ograniči koliko starih uzoraka ostaje.

**Clamp (ograničavanje svijetlih uzoraka):** rijetki, vrlo svijetli uzorci (npr. zraka koja se rasprši u magli i zatim pogodi malo svjetlo) prave svijetle tačkice koje se dugo ne usrednje. `--clamp C` svaki uzorak čija je najveća komponenta boje veća od C proporcionalno umanji na C. Šum se smanji, ali se gubi dio svjetlosti, pa je slika tamnija. Mjerenje na 300×300 i 300 spp (urađeno dok je scena još imala veliku sferu magle):

| `--clamp` | šum u tamnoj pozadini | šum na podu | prosječna svjetlina |
|---|---|---|---|
| 0 (isključeno) | 24,0 | 14,8 | 68,3 |
| 10 | 24,0 | 14,8 | 68,3 (nema efekta, svjetlo ima jačinu 7) |
| 3 | 16,3 | 10,9 | 54,7 |
| 1 | 9,7 | 6,3 | 37,8 |

`--clamp 3` smanjuje šum za oko 30 %, ali je slika oko 20 % tamnija. Najveći dio šuma u ovoj sceni ne dolazi od pojedinačnih tačkica nego od malog broja uzoraka koji pogode svjetlo, pa ga clamp ne može ukloniti bez potamnjenja. Za to bi trebalo uzorkovanje svjetla (light sampling).

Za mjerenje se koristi `--no-window`. Primjer s istim parametrima kao brza verzija scene 9 u `raytracer`-u:

```
./build/Release/interactive --no-window --width 400 --depth 4 --max-spp 250
```

Na Apple M5 (jedna nit, finalna scena bez velike sfere magle) prva slika (1 spp) se pojavi za oko 0,08 s, 50 spp nakon oko 3,2 s, a 250 spp nakon oko 16,2 s. `raytracer` za istu sliku (`final_scene(400, 250, 4)`) treba oko 13,7 s, ali prvu sliku daje tek na kraju. Akumulacija je ukupno nešto sporija jer se nakon svakog prolaza ponovo računa prikazana slika (prosjek i gama korekcija za svaki piksel). Na više niti (`--threads 0`) ova vremena su kraća.

## Odabir scene

Scena se bira opcijom `--scene N` programa `raytracer`:

| # | Scena |
|---|---|
| 0 | finalna scena (podrazumijevano) |
| 1 | `bouncing_spheres` |
| 2 | `checkered_spheres` |
| 3 | `earth` |
| 4 | `perlin_spheres` |
| 5 | `quads` |
| 6 | `simple_light` |
| 7 | `cornell_box` |
| 8 | `cornell_smoke` |
| 9 | `final_scene` u većem kvalitetu |

Za finalnu scenu (0) parametre mijenjaju opcije `--width`, `--spp` i `--depth`, koje odgovaraju argumentima funkcije `final_scene(širina, uzorci_po_pikselu, max_dubina)`:

- `final_scene(800, 10000, 40)`: visok kvalitet (traje vrlo dugo)
- `final_scene(400, 1000, 20)`: podrazumijevano, dobar kvalitet, oko 110 s na Apple M5 (jedna nit)
- `final_scene(400, 250, 4)`: brza testna verzija (lošiji kvalitet slike), oko 14 s; s njom su rađena mjerenja u izvještajima

Što su veći `samples_per_pixel` i `max_depth`, slika je kvalitetnija, ali je renderovanje sporije.

**Napomena 1:** scene 3 i 9 koriste `images/earthmap.jpg`. Datoteka mora biti dostupna pri pokretanju, inače se tekstura neće učitati.

**Napomena 2:** scena 1 je brskorisna jer je motion blur izbačen iz koda
