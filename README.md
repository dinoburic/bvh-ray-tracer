# BVH Ray Tracer (C++)

Path tracer u C++-u, rađen prema knjizi _Ray Tracing: The Next Week_ (Peter Shirley, Trevor David Black, Steve Hollasch), u okviru predmeta Paralelni računarski sistemi (ETF Sarajevo, projekat P16). Projekat se fokusira na ubrzanje renderovanja: **BVH** (Bounding Volume Hierarchy), paralelizaciju sa **OpenMP**-om i **SIMD** testom presjeka zrake s kutijama.

![Finalna scena (scena 10), 400×400, 1000 uzoraka po pikselu, dubina 20](docs/slike/finalna_scena.png)

_Finalna scena (`--scene 10`) na kojoj su rađena sva mjerenja: pod od kutija, staklene i metalne sfere, sfera s Perlin teksturom, Zemlja (`earthmap.jpg`), plava staklena sfera s maglom unutra, oblak malih sfera i jedno svjetlo._

**📄 Finalni izvještaj:** [`docs/finalni izvjestaj/Finalni Izvjestaj - BVH Ray Tracer.pdf`](<docs/finalni izvjestaj/Finalni Izvjestaj - BVH Ray Tracer.pdf>): pregled cijelog projekta, najbolja paralelna i SIMD verzija, mjerenja i objašnjenja.

**Brzi start (Windows, Visual Studio):** iz foldera `Project/` pokrenuti `cmake -B build`, zatim `cmake --build build --config Release`, pa `build\Release\raytracer.exe --mode openmp --threads 0 --spp 100 --out output\slika.ppm`. Detalji su u odjeljku [Build](#build).

## Sadržaj

- [Šta je urađeno](#šta-je-urađeno)
- [Najvažniji rezultati](#najvažniji-rezultati)
- [Build](#build) ([Windows](#windows-visual-studio--msvc) · [macOS](#macos-apple-clang--homebrew-libomp) · [Linux](#linux))
- [Pokretanje: `raytracer`](#pokretanje-raytracer)
- [OpenMP: niti i raspored](#openmp-niti-i-raspored)
- [SIMD: BVH4](#simd-bvh4)
- [Interaktivni pregled (`interactive`)](#interaktivni-pregled-interactive)
- [Animacija (`animation`)](#animacija-animation)
- [Neon Coast: scena za GPU fazu](#neon-coast-scena-za-gpu-fazu)
- [Prolaz kroz scenu (`walkthrough`)](#prolaz-kroz-scenu-walkthrough)
- [Mjerenje performansi](#mjerenje-performansi)
- [Struktura projekta](#struktura-projekta)
- [Mogućnosti renderera](#mogućnosti-renderera)

## Šta je urađeno

Projekat je rađen u pet faza (checkpointa) i završen finalnim izvještajem, a zatim je počela priprema za GPU (Checkpoint 6). Svi izvještaji (PDF i izvorni Markdown/Word) su u folderu [`docs/`](docs/).

| Faza | Šta je urađeno |
| ---- | -------------- |
| **Checkpoint 1** | Pregled naučnih radova o BVH-u i paralelnom praćenju zraka (Embree, PLOC, paralelna izgradnja BVH-a, ...). |
| **Checkpoint 2** | Sekvencijalna implementacija prema knjizi: materijali, teksture, kvadri, instance, volumeni, `aabb` i binarni BVH, 9 scena. |
| **Checkpoint 3** | Animacija kamere u **GLFW** prozoru, interaktivni pregled s vremenskom (progresivnom) akumulacijom, profilisanje (Apple Instruments, AMD uProf), `--clamp`, izbacivanje velike sfere magle. |
| **Checkpoint 4** | Reprojekcija akumulirane slike pomoću **motion vektora** i odluka po kvadrantima; zajednički temelj za paralelizaciju (generator slučajnih brojeva po niti, sjeme po redu, pa paralelna slika mora biti **bit po bit ista** kao sekvencijalna); prva **OpenMP** verzija; prvi (neuspješni) SIMD test kutije. |
| **Checkpoint 5** | Ručna paralelizacija sa `std::thread` i poređenje s OpenMP-om (OpenMP je jednako brz, pa je zadržan samo on); popravka OpenMP verzije `interactive`-a (jedna paralelna petlja po prolazu); mjerenje 13 OpenMP rasporeda; analiza zašto efikasnost pada s brojem niti; **BVH4 sa AVX2 SIMD** testom 4 kutije odjednom; skripte za mjerenje. |
| **Finalni izvještaj** | Pregled svih faza, najbolja paralelna verzija (OpenMP po redovima, mali komadi posla) i najbolja vektorizacija (BVH4 + AVX2), ukupno ubrzanje i zašto ubrzanje nije linearno (`docs/finalni izvjestaj/`). |
| **Checkpoint 6** | Priprema za GPU: nova scena Neon Coast (scene 11 i 12, generisana kodom), novi **path tracer** s direktnim uzorkovanjem sunca i neona (RIS preko mreže svjetala), program **`walkthrough`** za kretanje kroz scenu u realnom vremenu na CPU-u (reprojekcija, denoiser, puna geometrija pri kretanju, prikaz od 60 Hz) i mjerenje OpenMP ubrzanja jednog frejma (`docs/checkpoint 6/`). |

## Najvažniji rezultati

Sve slike paralelnih i SIMD verzija su **bit po bit iste** kao sekvencijalna (`image_check = identical` u CSV-ovima).

**Ukupno ubrzanje u odnosu na sekvencijalnu verziju** (jedna nit, binarni BVH, bez SIMD-a; finalna scena 400×400, 100 spp, dubina 20):

| Šta je uključeno | Intel i5-1135G7 | Apple M5 |
| ---------------- | --------------: | -------: |
| sekvencijalno (osnova) | 29,77 s | 11,38 s |
| samo SIMD (BVH4 + AVX2, 1 nit) | **1,47×** | — (nema AVX2) |
| samo OpenMP (binarni BVH) | 3,21× (8 niti) | 5,31× (10 niti) |
| BVH4 + OpenMP | 3,74× (8 niti) | **6,28×** (10 niti, 1,81 s) |
| **BVH4 + AVX2 SIMD + OpenMP** | **4,41×** (8 niti, 6,75 s) | — |

Sam BVH (u odnosu na provjeru svih objekata bez BVH-a) skraćuje renderovanje finalne scene oko 38 puta (finalni izvještaj).

**OpenMP, finalna scena 400×400, 100 spp, dubina 20, raspored `dynamic,1`:**

| Niti | Apple M5 (4 P + 6 E jezgri) | Intel i5-1135G7 (4 jezgre / 8 niti) |
| ---: | --------------------------- | ----------------------------------- |
| 1 | 0,99× (sekvencijalno 11,38 s) | 1,00× (sekvencijalno 30,92 s) |
| 2 | 1,83× | 1,76× |
| 4 | 3,05× | 2,51× |
| 8 | 4,72× | **3,59×** (8,62 s) |
| 10 | **5,31×** (2,14 s) | — |

**Raspored posla je bitan.** Redovi slike traju od ~1 ms (pozadina) do ~82 ms (pod, staklo, magla). `static` (jedan blok redova po niti) zato daje jednoj niti najskuplji dio slike, pa ostale čekaju:

| Raspored (raytracer, 400×400, 50 spp, dubina 10) | Apple M5, 10 niti | i5-1135G7, 8 niti |
| ------------------------------------------------ | ----------------- | ----------------- |
| `static` | 3,12× | 2,76× |
| `static,1` (kružno, red po red) | **5,22×** | **4,07×** |
| `dynamic,1` | 4,79× | 4,00× |

**SIMD (BVH4 sa AVX2), i5-1135G7, 400×400, 100 spp, dubina 20:**

| | Binarni BVH (skalarno) | BVH4 (skalarno) | BVH4 + AVX2 SIMD | Ukupno ubrzanje |
| --- | ---: | ---: | ---: | ---: |
| sekvencijalno | 29,77 s | 23,43 s | 20,29 s | **1,47×** |
| 1 nit | 33,10 s | 24,21 s | 20,08 s | **1,65×** |
| 8 niti | 9,28 s | 7,95 s | 6,75 s | **1,38×** |

Nova struktura (BVH4) donosi 1,17–1,37×, a SIMD na to još 1,15–1,21×. Na Apple M5 (bez AVX2) sam BVH4 daje 1,13–1,18×. Detalji, objašnjenja i CSV fajlovi su u izvještaju za Checkpoint 5 (`docs/checkpoint 5/`) i u folderu `Project/benchmarks/results/`.

## Build

Sve komande se pokreću iz foldera **`Project/`**. Potrebni su CMake (≥ 3.14) i C++ kompajler. GLFW (za `animation` i `interactive`) CMake sam preuzme pri prvom `cmake -B ...` ako nije instaliran (potreban je internet). Build pravi četiri programa: `raytracer`, `interactive`, `animation` i `walkthrough`.

Pri konfigurisanju CMake ispiše šta je uključeno; provjeri ove redove:

```
-- AVX2: ON              (OFF na Apple M5 / ARM, vidi SIMD)
-- OpenMP found: enabled
```

### Windows (Visual Studio / MSVC)

Potreban je Visual Studio s "Desktop development with C++" (uključuje CMake i OpenMP). U **Developer Command Prompt**-u ili običnom `cmd`-u:

```
cd Project
cmake -B build
cmake --build build --config Release
```

Programi su u `build\Release\` (`raytracer.exe`, `interactive.exe`, `animation.exe`, `walkthrough.exe`). Na x86-64 se AVX2 (`/arch:AVX2`) uključuje sam.

### macOS (Apple clang + Homebrew libomp)

Apple clang nema svoj OpenMP, pa treba instalirati `libomp` (jednom). CMake ga sam pronađe preko Homebrew-a:

```
brew install libomp        # obavezno za OpenMP
brew install glfw          # nije obavezno, inače ga CMake preuzme sam

cd Project
cmake -B build/Release -DCMAKE_BUILD_TYPE=Release
cmake --build build/Release
```

Programi su u `build/Release/`. Ako u izlazu CMake-a piše `OpenMP not found`, `libomp` nije instaliran ili je build folder napravljen prije instalacije: obriši ga (`rm -rf build/Release`) i ponovi obje komande. Apple M5 je ARM, pa nema AVX2: `--bvh bvh4-simd` tu nije dostupan (`binary` i `bvh4` rade).

### Linux

```
cd Project
cmake -B build/Release -DCMAKE_BUILD_TYPE=Release
cmake --build build/Release
```

GCC i clang imaju OpenMP (za clang može trebati paket `libomp-dev`).

**Napomene:** `cmake -B ...` treba ponoviti samo kad se mijenja `CMakeLists.txt`; nakon izmjene koda dovoljna je druga komanda. Uvijek koristi **Release** build, Debug je višestruko sporiji.

## Pokretanje: `raytracer`

Iz foldera `Project/` (tekstura `images/earthmap.jpg` se traži u `images/` i u roditeljskim folderima, pa radi i iz `build\Release`). Folder za sliku (npr. `output`) program napravi sam.

```
# Windows (cmd ili PowerShell)
build\Release\raytracer.exe --out output\image.ppm

# macOS / Linux
./build/Release/raytracer --out output/image.ppm
```

Bez opcija se renderuje finalna scena 400×400, 1000 uzoraka, dubina 20, na jednoj niti (oko 110 s na Apple M5). Brža probna verzija: `--spp 100` (oko 11 s), ili s više niti (ispod).

| Opcija | Značenje | Podrazumijevano |
| ------ | -------- | --------------- |
| `--scene N` | scena, vidi tabelu ispod | 10 |
| `--width W` / `--spp N` / `--depth D` | širina (= visina), uzorci po pikselu, dubina zrake | vrijednosti scene |
| `--mode M` | `sequential` ili `openmp` | `sequential` |
| `--threads T` | broj OpenMP niti, 0 = sve logičke jezgre | 1 |
| `--bvh B` | `binary`, `bvh4` ili `bvh4-simd`, vidi [SIMD](#simd-bvh4) | `binary` |
| `--seed S` | sjeme slučajnih brojeva uzoraka (scena ostaje ista) | 0 |
| `--out FILE` | PPM u datoteku; `-` = standardni izlaz, `none` = bez slike | `-` |

Na kraju se ispiše vrijeme renderovanja (bez izgradnje scene i BVH-a) i red `RESULT ...` za skripte. PPM se otvara npr. u GIMP-u, IrfanView-u, Preview-u (macOS) ili [ImageMagick](https://imagemagick.org/)-u.

| # | Scena |
| --- | ----- |
| 1 | `bouncing_spheres` (motion blur je izbačen iz koda, pa sfere stoje) |
| 2 | `checkered_spheres` |
| 3 | `earth` |
| 4 | `perlin_spheres` |
| 5 | `quads` |
| 6 | `simple_light` |
| 7 | `cornell_box` |
| 8 | `cornell_smoke` |
| 9 | `final_scene` 800×800, 10000 uzoraka, dubina 40 (visok kvalitet, traje vrlo dugo) |
| 10 | `final_scene` 400×400, 1000 uzoraka, dubina 20 (podrazumijevano) |
| 11 | `neon_coast` 1280×720, 256 uzoraka, dubina 10, vidi [Neon Coast](#neon-coast-scena-za-gpu-fazu) |
| 12 | `neon_coast` 1920×1080, 1024 uzorka, dubina 12 (visok kvalitet, za GPU fazu) |

Scene 3, 9 i 10 koriste `images/earthmap.jpg`. Kod scena 11 i 12 `--width` zadaje širinu, a visina je 9/16 širine.

## OpenMP: niti i raspored

`--mode openmp` dijeli **redove slike** među nitima jednom petljom `#pragma omp parallel for schedule(runtime)`. Raspored se bira varijablom okruženja `OMP_SCHEDULE` (npr. `static,1`, `guided,1`). **Ako varijabla nije postavljena, program koristi `dynamic,1`**, jer je `static` (jedan blok redova po niti, podrazumijevan u OpenMP-u) ovdje znatno sporiji (vidi [Najvažniji rezultati](#najvažniji-rezultati)).

```
# Windows (cmd ili PowerShell): sve logičke jezgre, raspored dynamic,1
build\Release\raytracer.exe --mode openmp --threads 0 --spp 100 --out output\openmp.ppm
build\Release\raytracer.exe --mode sequential --spp 100 --out output\seq.ppm

# Windows, drugi raspored: cmd
set OMP_SCHEDULE=static,1
# Windows, drugi raspored: PowerShell
$env:OMP_SCHEDULE="static,1"

# macOS / Linux
./build/Release/raytracer --mode openmp --threads 0 --spp 100 --out output/openmp.ppm
OMP_SCHEDULE=static,1 ./build/Release/raytracer --mode openmp --threads 0 --spp 100 --out output/openmp.ppm
```

Svaki red ima svoje sjeme slučajnih brojeva, pa je slika ista za svaki broj niti i svaki raspored, i ista kao `--mode sequential`. To se može provjeriti hešom (`certutil -hashfile output\openmp.ppm SHA256` i `certutil -hashfile output\seq.ppm SHA256` na Windowsu, `shasum -a 256 output/*.ppm` na macOS-u).

`interactive` koristi OpenMP podrazumijevano (`--mode openmp`) i raspored `dynamic,1` ako `OMP_SCHEDULE` nije postavljen; broj niti se bira sa `OMP_NUM_THREADS`.

Ručna verzija sa `std::thread` (statička, dinamička i guided podjela, po redovima i po pločicama) je napravljena, izmjerena i uklonjena: OpenMP je bio jednako brz ili brži, a podjela po pločicama sporija od podjele po redovima. Rezultati su u `Project/benchmarks/results/*_omp-vs-threads*.csv` i `*_threads-schedules_*.csv`, a obrazloženje u izvještaju za Checkpoint 5.

## SIMD: BVH4

`src/bvh4.h` sadrži BVH sa **4 djeteta po čvoru**. Kutije 4 djeteta su zapisane po osama (`lo[x][0..3]`, `lo[y][0..3]`, ...), pa jedan AVX2 registar (4 `double` vrijednosti) drži istu osu sve 4 kutije i **jedna zraka se testira protiv 4 kutije jednom instrukcijom**. Stablo je oko dvaput pliće, čvorovi su u jednom nizu (bez `shared_ptr` i virtualnog poziva po čvoru), a djeca se obilaze od bližeg ka daljem.

| `--bvh` | Šta je |
| ------- | ------ |
| `binary` | stari binarni BVH (`bvh.h`), osnova za poređenje (podrazumijevano) |
| `bvh4` | BVH4, 4 kutije se testiraju jedna za drugom (skalarno) |
| `bvh4-simd` | isto stablo i isti obilazak, 4 kutije jednom AVX2 instrukcijom (samo x86-64) |

`binary` → `bvh4` mjeri dobitak od strukture, a `bvh4` → `bvh4-simd` dobitak samo od SIMD-a. Sve tri varijante daju bit po bit istu sliku.

**Pokretanje (Windows / x86-64, AVX2 je uključen sam):**

```
build\Release\raytracer.exe --spp 100 --bvh binary    --out output\binary.ppm
build\Release\raytracer.exe --spp 100 --bvh bvh4      --out output\bvh4.ppm
build\Release\raytracer.exe --spp 100 --bvh bvh4-simd --out output\bvh4simd.ppm
build\Release\raytracer.exe --spp 100 --bvh bvh4-simd --mode openmp --threads 0 --out output\bvh4simd_omp.ppm
```

Na macOS-u / Linuxu isto, sa `./build/Release/raytracer`. `interactive` prima istu opciju (`--bvh bvh4-simd`).

**AVX2 u buildu:** CMake opcija `ENABLE_AVX2` je uključena na x86-64 (`/arch:AVX2` na MSVC-u, `-mavx2 -mfma` na GCC/clangu), a isključena na ARM-u. Bez AVX2 `--bvh bvh4-simd` javi grešku i izađe s kodom 3. Build bez AVX2 na x86: `cmake -B build -DENABLE_AVX2=OFF`. Na Apple M5 (ARM) nema AVX2, a NEON verzija nije napravljena, pa se tu može porediti samo `binary` i `bvh4`.

Raniji pokušaj (`aabb::hit_simd`, jedna zraka protiv jedne kutije, ose x, y, z u registru) je uklonjen: koristio je 3 od 4 mjesta registra, a pakovanje i horizontalni min/max su koštali više nego što je ušteđeno (oko 8–11 % sporiji od skalarnog).

## Interaktivni pregled (`interactive`)

Prikazuje finalnu scenu (ili Neon Coast sa `--scene 11`, vidi [ispod](#neon-coast-scena-za-gpu-fazu)) u prozoru u kojem se kamera pomjera mišem ili tastaturom. Svaki prolaz renderuje **1 uzorak po pikselu** i dodaje ga u bafer (vremenska akumulacija), pa se slika pojavi odmah i postepeno postaje čistija. Kad se kamera pomjeri, stara slika se **reprojektuje pomoću motion vektora**, a briše se samo dio slike koji nema historiju.

```
# Windows
build\Release\interactive.exe

# macOS / Linux
./build/Release/interactive
```

| Kontrola | Akcija |
| -------- | ------ |
| prevlačenje mišem / strelice | kamera kruži oko scene |
| `W` / `S` ili scroll | primicanje / udaljavanje |
| `V` | prebacivanje između slike i prikaza motion vektora |
| `R` | povratak na početni pogled |
| `F` | prebacivanje između prozora i cijelog ekrana (rezolucija slike ostaje ista) |
| `P` | snimi trenutnu sliku u `output/accumulated_<spp>spp_XX.png` |
| `ESC` ili `Q` | izlaz |

| Opcija | Značenje | Podrazumijevano |
| ------ | -------- | --------------- |
| `--scene N` | `10` = finalna scena, `11` = Neon Coast (16:9) | 10 |
| `--fullscreen` | prozor preko cijelog ekrana; slika dobija oblik ekrana i njegovu rezoluciju (u tačkama ekrana, na Retini pola fizičkih piksela), osim ako je zadat `--width` | — |
| `--width W` / `--depth D` | širina slike, maksimalna dubina zrake | 400 / 20 (Neon Coast: 640 / 10) |
| `--max-spp N` | zaustavi akumulaciju na N uzoraka | 1000 |
| `--mode M` | `openmp` ili `sequential` | `openmp` ako postoji |
| `--bvh B` | `binary`, `bvh4` ili `bvh4-simd` | `binary` |
| `--refresh-hz N` | koliko puta u sekundi se prozor najviše osvježava | 30 |
| `--clamp C` | ograniči svjetlinu svakog uzorka na C (manje svijetlih tačkica, tamnija slika) | 0 (isključeno) |
| `--keep-motion PX` | kvadrant s prosječnim pomakom do PX piksela zadržava punu historiju | 3 |
| `--move-history N` | kvadrant s većim pomakom zadrži reprojektovanu sliku s težinom N uzoraka | 32 |
| `--history-cap N` | iz historije zadrži najviše N uzoraka po pikselu | 0 (sve) |
| `--no-reproject` | briši cijeli bafer pri svakom pomjeranju (za poređenje) | — |
| `--move-test DEG` | uz `--no-window`: okreni kameru za DEG stepeni, reprojektuj i ispiši pomak po kvadrantima | — |
| `--no-window` | bez prozora: akumulira do `--max-spp`, ispiše vremena, snimi PNG i izađe | — |
| `--out DIR` | folder za snimljene slike | `output` |

Kako radi paralelizacija: cijeli prolaz je **jedan** `#pragma omp parallel for`, pa se niti sreću samo na kraju prolaza. OpenMP nit 0 je glavna nit i nakon svakog svog reda opslužuje prozor (GLFW i OpenGL smiju samo iz glavne niti). Pomjeranje kamere usred prolaza zaustavi prolaz, uradi reprojekciju i pokrene novi. Reprojekcija za 400×400 traje oko 21–31 ms na Apple M5, a jedan prolaz s dubinom 20 oko 130 ms (sekvencijalno). Detalji reprojekcije su u izvještaju za Checkpoint 4.

## Animacija (`animation`)

Snima finalnu scenu iz više uglova: kamera obilazi scenu po zatvorenoj putanji, za svaku poziciju se renderuje jedan frejm i snimi kao `output/frames/frame_XXXX.png`. U GLFW prozoru se vidi kako se frejm iscrtava, a na kraju se frejmovi puštaju u petlji.

```
# Windows
build\Release\animation.exe --frames 36 --width 200 --spp 20      # brzi pregled (~pola minute)

# macOS / Linux
./build/Release/animation --frames 36 --width 200 --spp 20
```

| Opcija | Značenje | Podrazumijevano |
| ------ | -------- | --------------- |
| `--frames N` | broj frejmova za jedan krug kamere | 72 |
| `--width W` / `--spp S` / `--depth D` | veličina, uzorci, dubina | 400 / 1000 / 20 |
| `--fps F` | brzina reprodukcije | 24 |
| `--threads T` | broj niti (0 = sva jezgra) | 1 |
| `--out DIR` | folder za PNG frejmove | `output/frames` |
| `--no-window` | samo renderuje PNG frejmove, bez prozora | — |

Tasteri: `SPACE` pauza, `←`/`→` frejm nazad/naprijed, `↑`/`↓` brže/sporije, `ESC` ili `Q` izlaz. Video od frejmova: `ffmpeg -framerate 24 -i output/frames/frame_%04d.png -c:v libx264 -pix_fmt yuv420p output/animation.mp4`. Podrazumijevanih 72 frejma s 1000 spp traje oko 2 h na jednoj niti; za probu kvaliteta koristi `--frames 1`.

## Neon Coast: scena za GPU fazu

Za narednu fazu (paralelizacija na GPU) napravljena je nova, mnogo zahtjevnija scena (`--scene 11` i `--scene 12`): obalni bulevar u zlatnom satu, odmah nakon ljetne kiše. Sunce zalazi između palmi, pastelni Art Deco hoteli imaju neonske natpise, a mokri asfalt i lokve odražavaju sve oko sebe. Scena je originalna (svi oblici, nazivi i boje su naši) i cijela je generisana kodom, bez učitavanja modela. GPU verzija još nije urađena: za sada scena radi na CPU-u (sekvencijalno i sa OpenMP-om), s istim BVH-om (`--bvh binary` ili `bvh4`).

![Neon Coast (scena 12), 1920×1080, 1024 uzorka po pikselu](docs/slike/neon_coast.png)

| Dio scene | Kako je napravljen |
| --------- | ------------------ |
| Hoteli | dva stila: klasični (mreža prozora, sjenila iznad prozora, stepenasti parapet) i *streamline* (zaobljen ugao, trakasti prozori i neon koji prate krivinu, okrugli toranj s neonskim prstenovima); tende, vertikalni natpisi, natpisi na krovu, staklene ograde balkona |
| Izlozi i prozori | *interior mapping* (tehnika iz igara): iza ravnog stakla se analitički računa zamišljena soba (zidovi, pod, plafon, lampa, police s robom, pult, krevet, zavjese), pa sobe imaju dubinu i paralaksu bez dodatne geometrije |
| Neon | oko 3200 svijetlećih cijevi (kapsule); slova su iz vlastitog fonta od linija i lukova |
| Palme | savijeno deblo (cijev od trouglova), 12–18 grana od stotina listića koji propuštaju svjetlo, kokosi |
| Automobili | karoserija napravljena iz poprečnih presjeka (glatka mreža trouglova) s udubljenjima za točkove i bočnim usisnikom; lak sa slojem laka (*clear coat*), staklo, gume, hromirane felge, kočioni diskovi, LED svjetla koja prate karoseriju, retrovizori s ogledalom, podsvjetljenje |
| Refleksije | mokri asfalt s lokvama, dva nebodera sa staklenom fasadom (jedan okrugli), izlozi, hromirana skulptura od sfera, aluminijska *diner* prikolica, felge, mokri pijesak, more s talasima |
| Ulica | semafori na lukovima iznad raskrsnica, staklena autobuska stanica sa svijetlećim posterom, ulične lampe, svjetla u dnu palmi, hidranti, parking-metri, klupe, kućice spasilaca, suncobrani, jedrilice |
| Nebo | proceduralni zalazak: gradijent, sjaj oko sunca, oblaci od šuma, izmaglica i sunčevi zraci |

U BVH-u je oko 690.000 trouglova, 16.000 kapsula, 3.700 četverouglova i 600 sfera. 3229 neonskih cijevi se uzorkuju kao svjetla (6766 komada, jer se duge cijevi dijele na komade do 0,6 m).

**Kako se renderuje.** Za ove dvije scene koristi se novi path tracer (`src/path_tracer.h`); stare scene (1–10) idu starim putem i daju bit po bit iste slike kao prije.

- Sunce i neon se uzorkuju direktno (*next event estimation*) na difuznim površinama i na mutnim odsjajima (mokri asfalt, hrapavi metal), čija je gustina smjerova poznata u zatvorenom obliku.
- Jedna od hiljada cijevi se bira pomoću RIS-a (ideja iz ReSTIR-a) i prostorne mreže svjetala: svaka ćelija od 4 m čuva 192 najvažnije cijevi (`src/lights.h`).
- Odsjaji su mikrofacetni, pa se na mokrom asfaltu odsjaj sunca i neona izdužuje u vertikalne trake, kao na pravoj mokroj ulici. Asfalt koristi GGX raspodjelu mikrofaseta (sjaj se mekano gasi umjesto da ima oštru ivicu) i blage neravnine. Odsjaj sunca u vlažnom asfaltu je umjetnički prigušen (`sun_lobe_scale`), da ostane topao sjaj, a ne bijeli stub; oštri odsjaji sunca u lokvama i na autima nisu dirani.
- Izmaglica i sunčevi zraci su jednostruko raspršenje sunčeve svjetlosti u zraku.
- Na kraju slijedi obrada kao u igrama (`src/postprocess.h`): ekspozicija, *bloom*, ACES tone mapping, kontrast, toniranje sjena i svjetla, vinjeta.

| Scena | Rezolucija | Uzorci | Dubina | Vrijeme (Apple M5, 10 niti, BVH4) |
| ----- | ---------- | -----: | -----: | --------------------------------: |
| 11 | 1280×720 | 256 | 10 | 583,4 s (9 min 43 s) |
| 12 | 1920×1080 | 1024 | 12 | 4942,5 s (82 min 23 s) |

```
# Windows (cmd ili PowerShell)
build\Release\raytracer.exe --scene 11 --mode openmp --threads 0 --bvh bvh4 --out output\neon_coast.ppm

# macOS / Linux
./build/Release/raytracer --scene 11 --mode openmp --threads 0 --bvh bvh4 --out output/neon_coast.ppm
```

Za brzi pregled: `--width 640 --spp 16` (nekoliko sekundi).

**Interaktivno.** Scena se može gledati i u `interactive` prozoru (GLFW), gdje se slika postepeno čisti (1 uzorak po pikselu po prolazu, reprojekcija pri pomjeranju kamere):

```
# Windows
build\Release\interactive.exe --scene 11 --bvh bvh4

# macOS / Linux
./build/Release/interactive --scene 11 --bvh bvh4

# preko cijelog ekrana, u rezoluciji ekrana
./build/Release/interactive --scene 11 --bvh bvh4 --fullscreen
```

Kamera kruži oko tačke u fokusu (kod crvenog auta) i ne spušta se ispod 0,4 m. U `interactive` i `walkthrough` programu scena ima i dio grada koji statična kamera ne vidi (vidi [Prolaz kroz scenu](#prolaz-kroz-scenu-walkthrough)). Slika se prikazuje s istom obradom kao statična slika (ekspozicija, kontrast, ACES, toniranje, vinjeta), ali bez *bloom*-a, jer on traži cijelu sliku. Bez dubinske oštrine, jer reprojekcija treba tačne pogotke kroz centar piksela. Na Apple M5 (10 niti) jedan prolaz traje oko 0,5 s na 640×360 i oko 2,5 s na 1470×826, pa preko cijelog ekrana (1470×956 na ovom MacBooku) treba nekoliko prolaza, tj. desetak sekundi, za prvu upotrebljivu sliku. Paralelna slika je i ovdje bit po bit ista kao sekvencijalna. Između `--bvh binary` i `bvh4` se kod ove scene razlikuje oko 1% piksela: kada zraka pogodi tačno zajedničku ivicu dva trougla, oba daju isto `t`, pa redoslijed obilaska odlučuje koji se uzima. Od tog mjesta se niz slučajnih brojeva u tom redu razlikuje, pa je šum drugačiji, a slika je statistički ista.

## Prolaz kroz scenu (`walkthrough`)

`walkthrough` je slobodno kretanje kroz Neon Coast u realnom vremenu, uz potpuni *path tracing* na CPU-u (OpenMP). Kamerom se upravlja kao u igrama (WASD i miš). Dok se kamera kreće, geometrija (ivice, natpisi, teksture, neon) je u punoj rezoluciji, a osvjetljenje se računa na pola rezolucije i zato je mekše. Kad kamera stane, slika se za nekoliko sekundi očisti do pune kvalitete.

![Walkthrough: raskrsnica noću (pogled 6), 960×540, nakon 45 s mirovanja (54 uzorka po pikselu), s HUD-om](docs/slike/walkthrough.png)

```
# Windows
build\Release\walkthrough.exe
build\Release\walkthrough.exe --fullscreen
build\Release\walkthrough.exe --tour --night

# macOS / Linux
./build/Release/walkthrough
./build/Release/walkthrough --fullscreen
./build/Release/walkthrough --tour --night
```

| Taster | Šta radi | Taster | Šta radi |
| ------ | -------- | ------ | -------- |
| W A S D | kretanje | povlačenje mišem | okretanje |
| Space / E | gore | desni klik | miš zarobljen (okretanje bez klika) / oslobođen |
| Q / C | dolje | strelice | okretanje |
| Shift | brže (×5) | točkić | zum (vidno polje) |
| Alt | sporije (×0,25) | + / − | brzina kretanja |
| 1–9 | prelet do sačuvanog pogleda | T | filmska tura |
| N | zlatni sat ↔ noć (prelaz 5 s) | O | foto režim (dubinska oštrina, autofokus) |
| [ / ] | otvor blende | G | denoiser uključen / isključen |
| P | screenshot (PNG u `output/`) | F | preko cijelog ekrana |
| U | HUD uključen / isključen | R | nazad na početak |
| L | pri kretanju: puna geometrija / sve na pola rezolucije | H | pomoć |
| ESC | oslobodi miš, pa izlaz | | |

| Opcija | Značenje |
| ------ | -------- |
| `--width W` | širina slike u mirovanju (podrazumijevano 960); pri kretanju pola |
| `--fullscreen` | preko cijelog ekrana, slika u omjeru ekrana |
| `--view N` / `--pose X,Y,Z,YAW,PITCH[,FOV]` | početni pogled (1–9) ili tačna poza (HUD ispisuje trenutnu) |
| `--night`, `--tour` | počni noću; počni filmsku turu |
| `--depth D` / `--move-depth D` | dužina putanje u mirovanju (10) / pri kretanju (4) |
| `--max-spp N` | koliko uzoraka po pikselu najviše (1024) |
| `--half-res-moving` | pri kretanju sve na pola rezolucije, i geometrija (stari način; taster L) |
| `--mode M` | `openmp` (podrazumijevano) ili `sequential` |
| `--bvh B` | `binary`, `bvh4` (podrazumijevano) ili `bvh4-simd` |
| `--no-window --view N --spp S` | renderuj pogled N sa S uzoraka u PNG (i očišćenu verziju) |
| `--bench [--frames F] [--save-frames]` | vremenski izmjeren let po turi, bez prozora |
| `--quit-after S` | izađi nakon S sekundi, sačuvaj sliku, ispiši fps (za testove) |

**Kako radi.** Na Apple M5 (10 niti) jedan uzorak po pikselu za 480×270 s dubinom 4 traje oko 160 ms. Da bi kretanje bilo tečno, kombinuje se nekoliko tehnika iz modernih igara s *ray tracingom*:

- **Dva režima.** Pri kretanju se osvjetljenje računa na pola rezolucije s kraćim putanjama (dubina 4), i samo za dio piksela po frejmu (svi, pola ili četvrtina), prema tome koliko je prethodni frejm trajao. U mirovanju se sve računa u punoj rezoluciji s dubinom 10, a uzorci se sabiraju do 1024 po pikselu.
- **Puna geometrija pri kretanju.** Primarne zrake su jeftine, pa se G-buffer svakog frejma računa u punoj rezoluciji. G-buffer na pola rezolucije se uzima iz njega: kamera na pola rezolucije ima centre piksela pomjerene za četvrtinu piksela, pa piksel (i, j) gleda tačno kroz piksel (2i+1, 2j+1) pune rezolucije. Osvjetljenje sa pola rezolucije se zatim vraća na punu zajedničkim bilateralnim filtrom (*joint bilateral upsampling*): svaki piksel uzima susjede s iste površine (nebo/površina, normala, udaljenost od ravni, boja), a detalj teksture dobija iz omjera svoje boje i interpolirane. Ono što primarna zraka vidi direktno (neon, osvijetljeni prozori, sobe iza stakla, nebo, izmaglica ispred površine) uzima se tačno iz pune rezolucije, kao u `trace_path`. Interpolira se samo ostatak svjetla. Zato se novi dijelovi kadra pri kretanju odmah pojavljuju oštri, a samo je meko osvjetljenje na pola rezolucije.
- **Reprojekcija.** Za svaki frejm se prvo bacaju primarne zrake (G-buffer: pozicija, normala, udaljenost, boja površine). Uzorci iz prethodnog frejma se prenose u novi piksel ako pogađa istu površinu (provjera udaljenosti i normale). Tako se šum ne vraća pri svakom pomaku. Pri kretanju se pamti najviše 6 frejmova, da slika ne kasni za kamerom.
- **Denoiser.** Filtar u stilu SVGF-a: 4 prolaza à-trous filtra 3×3, vođen varijansom svjetline, normalama, udaljenošću od ravni i bojom površine. Ivice i teksture ostaju oštre, a šum na ravnim površinama nestaje.
- **Prikaz 60 Hz.** Dok se naredni frejm renderuje, posljednja slika se svakih 16 ms preprojektuje na trenutnu kameru (piksel po piksel, prema dubini, kao *asynchronous reprojection* u VR-u). Okretanje kamere je zato glatko i kad render traje 200 ms. GLFW se poziva samo iz glavne niti, koja je i OpenMP nit 0 i između redova opslužuje prozor.
- **Sudari.** Kamera ne prolazi kroz zidove, aute i palme (zraka u smjeru kretanja, klizanje uz prepreku) i drži se iznad tla. Iza hotela, gdje ulice nisu modelovane, može samo iznad 30 m.
- **Pogledi, tura, noć.** Devet sačuvanih pogleda (bulevar, crveni auto, hromirana skulptura, diner, plaža, raskrsnica, iznad palmi, red hotela, okrugli stakleni neboder) s glatkim preletom. Filmska tura od 10 tačaka (49,5 s) ide po monotonom kubnom splajnu, koji ne prebacuje između tačaka, pa ne ulazi u tlo. Program provjerava da tura nigdje ne prolazi kroz scenu. Noćni režim mijenja nebo, sunce, ekspoziciju i bloom, a neon postaje glavno svjetlo.

Za kretanje je scena proširena dijelom koji statična kamera ne vidi: bulevar se nastavlja iza nje (hoteli, palme, lampe, auti, treća raskrsnica), a iza hotela su gradski blokovi s osvijetljenim prozorima. Taj dio se dodaje na kraj generatora scene, pa scene 11 i 12 u `raytracer`-u ostaju bit po bit iste. Prošireni grad ima 1.082.220 trouglova, 7594 četverougla, 25.177 kapsula, 928 sfera i 9998 neonskih svjetala.

**Mjerenja** (Apple M5, BVH4, let po cijeloj turi, 240 frejmova, osvjetljenje 480×270 s dubinom 4, sve sa denoiserom; `walkthrough --bench`, sva četiri mjerenja jedno za drugim; vremena u ms po frejmu):

| Geometrija | Način | ms po frejmu | fps | G-buffer + reprojekcija | Path tracing | Denoiser | Razvlačenje | Obrada |
| ---------- | ----- | -----------: | --: | ----------------------: | -----------: | -------: | ----------: | -----: |
| puna (960×540) | sekvencijalno | 1486,1 | 0,67 | 298,0 | 1072,8 | 42,2 | 21,5 | 51,6 |
| puna (960×540) | OpenMP, 10 niti | 238,6 | 4,19 | 50,8 | 162,1 | 9,6 | 5,0 | 11,0 |
| pola (480×270, `--half-res-moving`) | sekvencijalno | 1081,2 | 0,92 | 66,3 | 967,2 | 36,7 | – | 11,0 |
| pola (480×270, `--half-res-moving`) | OpenMP, 10 niti | 199,3 | 5,02 | 13,6 | 172,1 | 10,2 | – | 3,4 |

Ubrzanje je 6,23× s punom geometrijom i 5,43× s pola rezolucije. Puna geometrija košta oko 20% vremena frejma (238,6 umjesto 199,3 ms), uglavnom zbog četiri puta više primarnih zraka u G-bufferu. Path tracing je 68% vremena frejma (86% kod pola rezolucije), pa je to dio koji će GPU faza preuzeti. U prozoru (960×540, adaptivan broj piksela po frejmu) filmska tura je s punom geometrijom imala 6,2 renderovana frejma u sekundi i prikaz 48,4 fps (warp jedne slike 8,2 ms), a sa svim na pola rezolucije 8,5 renderovanih frejmova i prikaz 52,5 fps. Sekvencijalni i paralelni frejmovi su bit po bit isti (svaki red ima svoje sjeme).

## Mjerenje performansi

Skripte su u `Project/tools/`, koriste samo standardnu Python biblioteku (3.8+) i pokreću se iz foldera `Project/` nakon Release builda (`python` umjesto `python3` na Windowsu). Laptop treba biti na punjaču, u režimu visokih performansi, s ugašenim ostalim programima. Rezultati idu u `Project/benchmarks/results/<procesor>_<varijanta>_<datum>.csv`.

| Skripta | Šta mjeri |
| ------- | --------- |
| `benchmark_raytracer.py` | `raytracer`: sequential i openmp za 1, 2, 4, ... niti; medijan, ubrzanje, efikasnost, provjera da je slika identična sekvencijalnoj |
| `benchmark_interactive.py` | `interactive --no-window`: vrijeme akumulacije do N uzoraka po broju niti |
| `benchmark_raytracer_schedules.py` | `raytracer`: 13 OpenMP rasporeda (`static`, te `static`/`dynamic`/`guided` s komadima 1, 4, 8, 16), mjereno u krugovima |
| `benchmark_interactive_schedules.py` | isto za `interactive` |
| `merge_results.py` | spaja CSV-ove svih računara u `benchmarks/summary.md` |

```
python3 tools/benchmark_raytracer.py --quick                 # provjera da sve radi (~1 min)
python3 tools/benchmark_raytracer.py                         # 400x400, 100 spp, dubina 20, 3 ponavljanja
python3 tools/benchmark_raytracer.py --bvh bvh4-simd         # isto sa SIMD-om (i --bvh binary, --bvh bvh4)
python3 tools/benchmark_raytracer.py --threads 1,4,8,10      # zadani brojevi niti
python3 tools/benchmark_interactive.py
python3 tools/benchmark_raytracer_schedules.py               # svi rasporedi, sve logičke jezgre
python3 tools/merge_results.py
```

Skripte same postavljaju `OMP_SCHEDULE` (`--schedule`, podrazumijevano `dynamic,1`) i upisuju ga u CSV.

**Računari na kojima je mjereno:**

| Računar | Jezgre | SIMD | Napomena |
| ------- | ------ | ---- | -------- |
| Apple M5, macOS, Apple clang | 10: 4 performansne + 6 efikasnih | NEON (AVX2 nema) | OpenMP: `brew install libomp` |
| AMD Ryzen AI 9 HX 370 | 12 / 24 niti: 4 Zen 5 + 8 Zen 5c | AVX2, AVX-512 | |
| Intel Core i5-1135G7, Windows, MSVC | 4 / 8 niti (hyper-threading) | AVX2, AVX-512 | MSVC `/openmp` je OpenMP 2.0 |
| Intel Core i5-7200U, Windows | 2 / 4 niti (hyper-threading) | AVX2 | |

Svako builda kod kod sebe; binarni fajl preveden s AVX2 ne radi na računaru bez AVX2.

## Struktura projekta

```
docs/                 <- finalni izvještaj i izvještaji po checkpointima (PDF + izvor), slike za README
Project/
├── CMakeLists.txt
├── src/
│   ├── main.cc           <- raytracer (opcije, scene 1-12)
│   ├── interactive.cc    <- interaktivni pregled s akumulacijom i reprojekcijom
│   ├── walkthrough.cc    <- prolaz kroz Neon Coast u realnom vremenu
│   ├── walk/             <- kamera i sudari, G-buffer, reprojekcija, denoiser, HUD (za walkthrough)
│   ├── animation.cc      <- animacija kamere
│   ├── camera.h          <- kamera, render_row (jedan red slike, svoje sjeme)
│   ├── parallel_render.h <- sekvencijalno / OpenMP renderovanje cijele slike
│   ├── bvh.h, bvh4.h     <- binarni BVH; BVH4 sa AVX2 testom kutija, izbor --bvh
│   ├── scenes.h          <- finalna scena
│   ├── neon_coast/       <- scena Neon Coast (11, 12): materijali, grad, rekviziti, raspored
│   ├── path_tracer.h     <- path tracer s uzorkovanjem svjetla (za Neon Coast)
│   ├── lights.h, sky.h   <- neonske cijevi kao svjetla (RIS, mreža svjetala); nebo u zalasku
│   ├── triangle.h, capsule.h, mesh.h <- trouglovi, kapsule, generisanje mreža trouglova
│   ├── postprocess.h     <- bloom, tone mapping, kolor-grading
│   ├── gl_display.h      <- GLFW prozor
│   └── ...               <- materijali, teksture, geometrija (prema knjizi)
├── images/           <- earthmap.jpg (tekstura)
├── tools/            <- Python skripte za mjerenje
├── benchmarks/       <- results/*.csv: rezultati mjerenja sa svakog računara
└── output/           <- renderovane slike (nije u gitu)
```

## Mogućnosti renderera

- **Kamera:** podesiva pozicija, smjer, vidno polje i omjer stranica; antialiasing (više nasumičnih uzoraka po pikselu); dubinska oštrina (defocus blur).
- **Materijali:** `lambertian` (difuzni), `metal` (refleksija, podesivi fuzz), `dielectric` (staklo, refrakcija), `diffuse_light` (izvor svjetlosti), `isotropic` (raspršenje u volumenima).
- **Teksture:** jednobojna, šahovska (3D), slikovna (`stb_image`) i Perlin noise (turbulencija, mramor).
- **Geometrija:** sfere, četverouglovi (`quad`) i kutije (`box`), instance `translate` i `rotate_y`, volumeni konstantne gustoće (`constant_medium`: dim i magla).
- **Ubrzanje:** `aabb` (slab metoda), binarni BVH (podjela po najdužoj osi), BVH4 sa SIMD testom kutija, OpenMP paralelizacija po redovima.
- **Neon Coast (scene 11, 12):** trouglovi (Möller–Trumbore, glatke normale), kapsule, generisane mreže; materijali `glossy` (sloj laka), staklene fasade, tanko staklo, listovi, prozori sa sobama (*interior mapping*); path tracer s direktnim uzorkovanjem sunca i neona (RIS, mreža svjetala), mikrofacetni odsjaji, izmaglica i sunčevi zraci, naknadna obrada (bloom, ACES).
- **Izlaz:** PPM (`raytracer`), PNG (`interactive`, `animation`, `walkthrough`).
