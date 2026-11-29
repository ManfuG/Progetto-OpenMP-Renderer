#include <iostream>
#include <vector>
#include <string>
#include <fstream>
#include <sstream>
#include <algorithm>

// Esecuzione d'esempio: ./seq_renderer data/4096x4096/circles_10k.csv 4096

// Definizione della struttura dati per i cerchi e per le immagini

struct Circle {
    double x, y, z, R, G, B, alpha;
    int r;
};

struct Pixel {
    double R, G, B;
};

// Funzione di lettura e scrittura del dataset

std::vector<Circle> loadCircles(const std::string& filename) {

    std::ifstream file(filename);
    std::vector<Circle> circles;
    std::string line;

    // Salta l'intestazione

    std::getline(file, line);

    while (std::getline(file, line)) {

        std::replace(line.begin(), line.end(), ',', ' ');

        std::istringstream ss(line);
        Circle c;

        ss >> c.x >> c.y >> c.z >> c.r >> c.R >> c.G >> c.B >> c.alpha;

        circles.push_back(c);
    }

    return circles;
}

// Main del programma

int main(int argc, char* argv[]) {

    // Inizializzazione dell'immagine bianca

    const int W = std::stoi(argv[2]);
    const int H = W;

    std::vector<Pixel> image(
        static_cast<size_t>(W) * H,
        Pixel{1.0, 1.0, 1.0}
    );

    // Caricamento dei dati (i dati sono stati generati già ordinati per z, quindi non serve riordinarli)

    std::vector<Circle> circles = loadCircles(argv[1]);

    return 0;
}

























