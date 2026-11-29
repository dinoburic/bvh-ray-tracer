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

references:
  - "Nehab, D., Sander, P. V., Lawrence, J., Tatarchuk, N., Isidoro, J. R. (2007). Accelerating Real-Time Shading with Reverse Reprojection Caching. Graphics Hardware 2007."
  - "Karis, B. (2014). High-Quality Temporal Supersampling. SIGGRAPH 2014, Advances in Real-Time Rendering in Games."
  - "Schied, C. et al. (2017). Spatiotemporal Variance-Guided Filtering: Real-Time Reconstruction for Path-Traced Global Illumination. High Performance Graphics 2017."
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
