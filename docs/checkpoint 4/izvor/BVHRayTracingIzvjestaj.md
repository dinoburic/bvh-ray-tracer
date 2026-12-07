---
title: "P16: BVH Ray Tracer"
doc_type: Projektni izvještaj
milestone: Checkpoint 4
subject: Paralelni računarski sistemi
mentor: Tarik Hrnjić, MA
authors:
  - { name: Dino Burić, id: 2502/2026 }
  - { name: Ali Fazlić, id: 2590/2026 }
  - { name: Zijad Doglod, id: 2576/2026 }
  - { name: Ajdin Dželo, id: 2527/19540 }
date: Sarajevo, novembar 2026.
footer: "P16: BVH Ray Tracer  |  Checkpoint 4"

abstract: |
  U Checkpointu 3 interaktivni pregled s vremenskom akumulacijom (temporal
  accumulation) brisao je cijeli bafer pri svakom pomjeranju kamere. Sada akumuliranu
  sliku reprojektujemo pomoću vektora kretanja (motion vectors) i odluku o
  zadržavanju historije donosimo za svaki od četiri kvadranta slike. Odmah nakon
  okreta kamere za 5° greška u odnosu na referentnu sliku je oko 22 umjesto 64, a
  reprojekcija traje oko 21–31 ms, manje od jednog prolaza akumulacije (130 ms).
  Zatim smo pripremili zajednički temelj za paralelizaciju (OpenMP, std::thread i
  SIMD), koja se mjeri na četiri različita računara: generator slučajnih brojeva po
  niti koji daje istu scenu na svim kompajlerima, renderovanje po redovima s
  vlastitim sjemenom, tako da ispravna paralelna slika mora biti identična
  sekvencijalnoj, te skriptu za mjerenje i spajanje rezultata. OpenMP verzija dijeli
  redove slike među nitima; najbolji raspored, `guided,1`, daje ubrzanje 2,92× sa 4
  niti, a interaktivni pregled 3,58× sa 8 niti. Ručna AVX2 verzija testa presjeka s
  kutijom daje identičnu sliku, ali je oko 11 % sporija od skalarne, jer je posao po
  pozivu premali.

references:
  - "Nehab, D., Sander, P. V., Lawrence, J., Tatarchuk, N., Isidoro, J. R. (2007). Accelerating Real-Time Shading with Reverse Reprojection Caching. Graphics Hardware 2007."
  - "Karis, B. (2014). High-Quality Temporal Supersampling. SIGGRAPH 2014, Advances in Real-Time Rendering in Games."
  - "Schied, C. et al. (2017). Spatiotemporal Variance-Guided Filtering: Real-Time Reconstruction for Path-Traced Global Illumination. High Performance Graphics 2017."
  - "Matsumoto, M., Nishimura, T. (1998). Mersenne Twister: A 623-Dimensionally Equidistributed Uniform Pseudo-Random Number Generator. ACM Transactions on Modeling and Computer Simulation, 8(1)."
---

# Reprojekcija akumulirane slike

Asistent je predložio da se pri pomjeranju kamere ne briše cijeli bafer, nego da se
iskoriste vektori kretanja (motion vectors), da se pri malim pomacima zadrži
postojeća slika i da se slika podijeli na četiri dijela.

## Motion vektori

Motion vektor piksela je pomak koji tačka scene vidljiva u tom pikselu napravi na
ekranu između dva kadra. Na tome se zasniva reprojekcija (reverse reprojection
caching) [1] i vremensko antialiasovanje (TAA) [2]. Isti princip koriste i metode za
uklanjanje šuma kod praćenja putanja (path tracing) u realnom vremenu [3]. Za svaki
piksel pamtimo poziciju u svijetu prve površine koju pogodi zraka kroz centar
piksela (G-buffer). Kad se kamera pomjeri, za svaki piksel novog pogleda ispalimo
jednu primarnu zraku, a dobijenu poziciju projektujemo u stari pogled. Razlika nove
i stare pozicije piksela je motion vektor. Staru boju i broj uzoraka uzimamo
bilinearno, ali samo od susjednih piksela koji su vidjeli istu površinu (pozicije
bliže od 1,5 % udaljenosti od kamere). Ako takvog nema, površina ranije nije bila
vidljiva (disokluzija) i piksel kreće od nule. Broj uzoraka se zato vodi po pikselu,
a prolaz akumulacije preskače piksele koji već imaju zadani broj uzoraka.

## Odluka po kvadrantima

Za svaki kvadrant računamo prosječnu dužinu motion vektora, samo za piksele koji
vide površinu (pozadina je jednobojna, pa je njena historija uvijek tačna). Ako je
prosjek do 3 piksela, kvadrant zadržava cijelu historiju. Ako je veći, zadržava
reprojektovanu sliku s težinom od samo 32 uzorka, pa je novi uzorci postepeno
zamijene. U prvoj verziji takav kvadrant se brisao, ali se pri običnom pomjeranju
mišem (3–6° između dva osvježavanja, tj. 8–20 piksela) tada i dalje brisala cijela
slika.

| Okret kamere | Gore lijevo | Gore desno | Dolje lijevo | Dolje desno |
|---|---|---|---|---|
| 1° | 2,68 px | 3,85 px | 1,99 px | 2,57 px |
| 5° | 13,79 px | 19,54 px | 9,60 px | 13,28 px |

: Prosječan pomak po kvadrantu pri okretu kamere oko scene (400×400).

Gornji kvadranti se pomjeraju više jer su objekti u njima dalje od tačke oko koje
kamera kruži (tabela 1). Pri okretu od 1° samo gornji desni kvadrant pređe prag
(slika 1). Historija se pronađe za 98–100 % piksela pri okretu od 1°, a za
86–100 % pri okretu od 5°.

![Okret kamere za 1° nakon 100 uzoraka po pikselu. Lijevo: prije okreta. Sredina: motion vektori (crvena: horizontalni, zelena: vertikalni pomak; crno: bez historije; zatamnjen kvadrant: iznad praga). Desno: slika odmah nakon reprojekcije.](reprojekcija_1_stepen.png){width=11.5cm}

## Rezultati

Poredili smo tri varijante nakon okreta za 5°, poslije 100 uzoraka u početnom
pogledu: brisanje bafera (kao u Checkpointu 3), reprojekciju s težinom 32 i punu
historiju (svih 100 uzoraka). Greška je RMSE vrijednosti piksela (0–255) u odnosu na
referentnu sliku s 2000 uzoraka, renderovanu s drugim sjemenom generatora.

| Novih uzoraka | 0 | 1 | 16 | 64 | 256 | 512 |
|---|---|---|---|---|---|---|
| brisanje | — | 63,6 | 43,7 | 23,2 | 11,3 | **8,3** |
| reprojekcija, težina 8 | 22,2 | 24,1 | 26,8 | 19,5 | 11,1 | **8,3** |
| reprojekcija, težina 32 | 22,2 | 22,4 | 20,7 | 16,8 | **10,9** | 8,4 |
| puna historija | 22,2 | **22,3** | **19,4** | **15,5** | 11,2 | 8,9 |

: RMSE nakon okreta kamere za 5° (manje je bolje).

Reprojekcija je znatno bolja od brisanja: brisanju treba oko 64 nova uzorka da dođe
do greške koju reprojekcija ima odmah (slika 2). Puna historija je najbolja na
početku, ali na 512 uzoraka postaje lošija od brisanja, jer zadržava grešku
reprojekcije (zamućenje, odsjaji na metalu i staklu koji zavise od smjera gledanja).
Težina 8 je premala, pa greška prvih uzoraka raste. Težina 32 je najbolji kompromis
i zato je podrazumijevana vrijednost.

![Okret za 5°, nakon jednog novog uzorka. Lijevo: brisanje. Sredina: reprojekcija s težinom 32. Desno: puna historija.](pomak_5_stepeni_1spp.png){width=11.5cm}

Kad se svi dijelovi slike pomjeraju slično, kao pri okretu oko scene, kvadranti daju
rezultat blizak punoj historiji. Veća korist se očekuje od odluke po manjim blokovima.

# Priprema za paralelizaciju

Paralelizaciju (OpenMP, `std::thread` i SIMD) radimo podijeljeno, a mjerimo na četiri
računara, navedena u tabeli 3 na kraju sekcije. Da bi rezultati bili uporedivi, prvo smo napravili zajednički
temelj koji koriste sva tri pristupa.

**Slučajni brojevi.** Program je koristio `std::rand()`, koji nije bezbjedan za
istovremeni poziv iz više niti. Pored toga, njegov niz brojeva nije propisan
standardom: MSVC i clang daju različite brojeve, pa bi računar s MSVC-om imao drugu
scenu (visine kutija, položaj sfera) i vremena ne bi bila uporediva. Zato svaka nit
sada ima svoj generator `std::mt19937` [4], čiji je niz isti na svim kompajlerima.
Scena se gradi na glavnoj niti prije renderovanja, pa je ista na sva četiri računara.

**Pokazivač na materijal.** Zapis o pogotku (`hit_record`) se kopira pri svakom
pogotku, a sadržavao je `shared_ptr<material>`. Svako kopiranje atomski mijenja
brojač referenci koji dijele sve niti, što pri više niti usporava rad. Zapis sada
sadrži običan pokazivač, a materijale i dalje posjeduju objekti scene.

**Renderovanje po redovima.** Nova metoda `camera::render_row(j, ...)` renderuje
jedan red slike i ne mijenja ništa zajedničko, pa je više niti smije pozivati
istovremeno. Prije reda se generator niti postavi na sjeme izvedeno iz broja reda.
Zato svaki red dobija iste slučajne brojeve bez obzira na to koja ga nit renderuje
i kojim redom, a **ispravna paralelna verzija mora dati bit po bit istu sliku kao
sekvencijalna**. To smo provjerili probnom verzijom s nitima koja redove renderuje
obrnutim redom: slika je bila identična za 1 do 10 niti. Podjela slike među nitima
nalazi se na jednom mjestu (`parallel_render.h`), gdje se dodaju OpenMP verzija i
verzija sa `std::thread`. SIMD ubrzava posao unutar `render_row` (npr. test presjeka
s kutijom `aabb::hit`, oko 25 % vremena prema profilu iz Checkpointa 3), pa se
kombinuje s obje.

Ove izmjene nisu promijenile sekvencijalno vrijeme. Na Apple M5 slika 300×300 s 50
uzoraka i dubinom 20 traje 3,28–3,31 s prije i 3,30–3,33 s poslije izmjena.

**Mjerenje.** Program `raytracer` sada prima parametre iz komandne linije (scena,
veličina, broj uzoraka, dubina, način i broj niti, sjeme) i ispisuje vrijeme
renderovanja bez izgradnje scene i BVH-a. Skripta `tools/benchmark.py` na svakom
računaru zapiše procesor, broj jezgri, operativni sistem i kompajler, pokrene sve
načine za 1, 2, 4, … niti do broja logičkih jezgri, tri puta za svaki slučaj, i
uzme medijan. Svaku paralelnu sliku uporedi sa sekvencijalnom i upiše rezultate u
CSV. Skripta `tools/merge_results.py` spaja CSV datoteke svih računara u tabele
ubrzanja i efikasnosti. Mjerenje se radi na sceni 400×400 sa 100 uzoraka i dubinom
20, s laptopima na punjaču i u režimu visokih performansi.

| Procesor | Arhitektura | Jezgre / niti | SIMD | Kompajler |
|---|---|---|---|---|
| Apple M5 | ARM64 | 10 (4 P + 6 E) / 10 | NEON | Apple clang 21 |
| AMD Ryzen AI 9 HX 370 | x86-64 | 12 / 24 | AVX2, AVX-512 | — |
| Intel Core i5-1135G7 | x86-64 | 4 / 8 | AVX2, AVX-512 | — |
| Intel Core i5-7200U | x86-64 | 2 / 4 | AVX2 | Clang 23.1.7 |

: Računari na kojima mjerimo paralelizaciju.

# OpenMP paralelizacija po redovima

Kako je opisano u prethodnoj sekciji, `camera::render_row` renderuje jedan red slike i
ne mijenja ništa zajedničko, pa su redovi nezavisni poslovi. OpenMP verzija u
`parallel_render.h` zato dijeli petlju po redovima jednom direktivom:

```cpp
#pragma omp parallel for num_threads(thread_count) schedule(runtime)
for (int j = 0; j < height; j++)
    cam.render_row(j, world, &image[size_t(j) * width], seed);
```

Broj niti se zadaje opcijom `--threads` (0 = sve logičke jezgre), a raspored opcijom
`schedule(runtime)`, tj. varijablom okruženja `OMP_SCHEDULE`, pa se `static`, `dynamic`
i `guided` porede bez ponovnog prevođenja. Brojač petlje je `int`, pa kod radi i s
OpenMP 2.0 iz MSVC-a. CMake pronalazi OpenMP sa `find_package(OpenMP)` i povezuje ga s
programima `raytracer` i `interactive`. Bez OpenMP-a projekt se i dalje prevodi, a
`--mode openmp` javlja grešku.

Raspored je važan jer redovi nisu jednako zahtjevni: redovi u kojima je samo pozadina
završe se brzo, a redovi sa staklom, metalom i maglom traju višestruko duže. Kod
statičkog rasporeda s velikim blokovima jedna nit dobije više skupih redova, a ostale
je čekaju na kraju petlje.

**Ispravnost.** Slika 200×200 s 10 uzoraka i dubinom 5 renderovana sekvencijalno i s
4 OpenMP niti ima identičan SHA-256 hash, kako i zahtijeva sjeme po redu. Vremena su
0,386 s i 0,133 s, tj. ubrzanje 2,90×.

**Raspored i veličina bloka.** Finalna scena 400×400, 50 uzoraka, dubina 10, 4 niti,
srednja vrijednost tri pokretanja (vrijeme renderovanja bez izgradnje scene i BVH-a):

| Blok | static | dynamic | guided |
|---:|---:|---:|---:|
| 1 | 3,295 s | 3,285 s | **3,242 s** |
| 4 | 3,434 s | 3,347 s | 3,325 s |
| 16 | 3,646 s | 3,726 s | 3,700 s |
| 64 | 4,144 s | 4,171 s | 3,914 s |

: Vrijeme renderovanja za različite rasporede OpenMP petlje (4 niti).

Najbolji je `guided,1` s ubrzanjem 2,92× u odnosu na sekvencijalnu verziju. Razlike
između rasporeda pri bloku 1 su male (oko 2 %), ali vrijeme jasno raste s veličinom
bloka: slika ima samo 400 redova, pa blok od 64 reda daje 7 poslova na 4 niti i
posljednje niti nemaju šta raditi. Zato je preporučeni raspored `guided,1`.

**Interaktivni pregled.** U programu `interactive` jedan prolaz akumulacije dodaje po
jedan uzorak svakom pikselu. Redovi se obrađuju u grupama od 16, a svaka grupa se
dijeli među OpenMP niti. Svaka nit mijenja samo svoje piksele u baferu akumulacije.
Između grupa glavna nit obrađuje događaje prozora (GLFW) i osvježava sliku (OpenGL),
jer te funkcije smiju zvati samo glavna nit. Zato prozor i dalje reaguje tokom prolaza,
a pomjeranje kamere prekida prolaz nakon tekuće grupe. Mjerenje bez prozora (400×400,
dubina 10, do 50 uzoraka, `guided,1`, srednja vrijednost pet pokretanja):

| Niti | Vrijeme | Ubrzanje | Efikasnost |
|---:|---:|---:|---:|
| 1 | 11,54 s | 1,00× | 100 % |
| 2 | 6,62 s | 1,74× | 87 % |
| 4 | 4,09 s | 2,82× | 71 % |
| 8 | **3,22 s** | **3,58×** | 45 % |

: Skaliranje interaktivnog pregleda s brojem OpenMP niti.

Efikasnost pada s brojem niti iz dva razloga. Grupa od 16 redova dijeli se na sve niti,
pa s 8 niti svaka dobije samo dva reda i niti češće čekaju jedna drugu na kraju grupe.
Pored toga, nakon svakog prolaza glavna nit sama računa prikazanu sliku, a taj dio
nije paralelizovan. Iznad 4 niti računar koristi i hyper-threading, gdje dvije niti
dijele jednu jezgru, pa ubrzanje raste sporije. Reprojekcija pri okretu kamere za 10°
traje 12,25 ms i radi ispravno s 4 niti.

# SIMD optimizacija AABB presjeka

Prema profilu iz Checkpointa 3, oko 25 % vremena odlazi na test presjeka zrake s
kutijom (`aabb::hit`), koji se poziva za svaki čvor BVH-a kroz koji zraka prolazi. Test
koristi slab metodu: za svaku od tri ose izračuna se kada zraka uđe u kutiju i kada
iz nje izađe, i zraka pogađa kutiju ako je najkasniji ulazak prije najranijeg izlaska.
Račun je isti za sve tri ose, pa je kandidat za SIMD.

**Automatska vektorizacija.** Kod je preveden s LLVM Clang 23.1.7 i zastavicama
`-O3 -march=native`, uz izvještaje kompajlera o vektorizaciji (`-Rpass=loop-vectorize`,
`-Rpass-missed=loop-vectorize`, `-Rpass=slp-vectorizer`). Kompajler petlju po osama u
`aabb::hit` nije vektorizovao: petlja ima samo tri prolaza i rani izlaz (`return
false` čim se interval isprazni), pa se ne isplati.

**Ručna implementacija.** Metoda `hit_simd` koristi AVX2 intrinzične funkcije
(`<immintrin.h>`) i radi s 256-bitnim registrima, u koje stanu četiri broja tipa
`double`. U registre se upišu koordinate početka zrake, smjer i granice kutije za ose
X, Y i Z (četvrto mjesto je neiskorišteno). Zatim se jednom naredbom računa za sve tri
ose:

- recipročna vrijednost smjera i vremena presjeka s obje granice kutije, `t0` i `t1`,
- bliže i dalje vrijeme po osi (`min` i `max` od `t0` i `t1`),
- horizontalni maksimum bližih vremena (ulazak u kutiju) i minimum daljih (izlazak).

Neiskorišteno četvrto mjesto se postavi na −∞ odnosno +∞, pa ne utiče na rezultat.
Za posebne slučajeve (smjer 0 po nekoj osi, beskonačne granice kutije, NaN) metoda
poziva originalnu skalarnu verziju `hit_scalar`, koja ih ispravno obrađuje. Bez AVX2
(npr. ARM, Apple M5) prevodi se samo skalarna verzija.

**Ispravnost.** Slike skalarne i SIMD verzije za iste parametre imaju identičan
SHA-256 hash:

`EF96F2DE5D15F042F5866522A7DC5AC09AA7B9A4746F7A588AE11C004A3CB216`

**Rezultati.** Mjereno na Intel Core i5-7200U (2,50 GHz), Clang Release, korištena je scena 7, rezolucija 1000×1000, 300 uzoraka po pikselu, maksimalna dubina zrake 20 i jedna nit. Obje verzije koristile su isto sjeme generatora slučajnih brojeva (seed=1);

Skalarna implementacija

821,00 s

Ručna SIMD (AVX2) implementacija

886,05 s

Razlika

+65,05 s (+7,93 %)

: Poređenje vremena renderovanja skalarne i SIMD implementacije na zahtjevnijoj sceni.

SIMD implementacija je u ovom testu bila približno 7,93 % sporija od skalarne. Iako se tri ose obrađuju paralelno pomoću AVX2 instrukcija, dodatni trošak pakovanja podataka u registre, provjere posebnih slučajeva i horizontalne redukcije poništava potencijalnu uštedu. Dodatno, skalarna implementacija može prekinuti provjeru čim utvrdi da zraka ne prolazi kroz kutiju, dok SIMD implementacija obrađuje sve tri ose.

Rezultati pokazuju da ručna vektorizacija ne garantuje ubrzanje, naročito kada se mali broj elemenata obrađuje jednom SIMD instrukcijom. Ipak, implementacija je funkcionalno ispravna i predstavlja osnovu za daljnje eksperimentisanje s vektorizacijom većeg broja zraka ili kutija istovremeno.

Potrebno je napomenuti da su prikazana vremena rezultat jednog mjerenja po varijanti, pa ih treba posmatrati kao eksperimentalni rezultat, a ne kao medijan višestrukih pokretanja.
