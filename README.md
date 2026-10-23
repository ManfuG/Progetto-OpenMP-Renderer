# Progetto Giacomo Manfucci - OpenMP Renderer

Questa è la repository di Giacomo Manfucci (7216633) del primo progetto del corso di Parallel Programming for Machine Learning del Corso di Laurea Magistrale in Intelligenza Informatica.

Ho scelto come progetto di parallelizzare un **renderer** che disegna cerchi (o altre forme) semi trasparenti tramite OpenMP in codice C++. 

## Guida operativa al progetto

- [Manuale PDF](manualeOpenMP.pdf): percorso dal problema al codice corretto, esperimenti, report e presentazione; requisiti delle slide distinti dalle buone pratiche. Il passo 3 guida la trasformazione di un algoritmo con procedura decisionale, quattro esempi C++ commentati (somme per riga, istogramma, stencil, prefix sum), wavefront e task; il passo 4 applica il metodo al renderer.
- [Sorgente LaTeX](manualeOpenMP.tex), compilabile da questa cartella con `xelatex -interaction=nonstopmode -halt-on-error manualeOpenMP.tex` (due volte).
- [Laboratorio didattico](guida_esempi/): esempio C++ completo, CMake e analisi CSV con grafici. Non è l'implementazione del renderer e i suoi tempi non sono risultati del progetto.

Il manuale cita slide/appunti e documentazione ufficiale esterna, comprende i comandi del laboratorio e dichiara quali percorsi sono stati effettivamente verificati.

Di seguito si riportano le indicazioni per: 

- Struttura del problema
- Hardware e software utilizzato
- Implementazione sequenziale 
- Implementazione parallela e tecniche di parallelizzazione
- Codice di analisi dei risultati 

## Struttura del problema

## Hardware e software utilizzato

## Implementazione sequenziale 

## Implementazione parallela e tecniche di parallelizzazione

## Codice di analisi dei risultati
