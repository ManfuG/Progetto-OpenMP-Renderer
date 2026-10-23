#include <omp.h>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#ifndef ENABLE_SIMD
#define ENABLE_SIMD 1
#endif

// Esempio didattico, non implementazione del renderer.
static double kernel(const double* x, double* y, int n, bool parallel) {
    double sum = 0.0;
    if (parallel) {
#if ENABLE_SIMD
#pragma omp parallel for simd default(none) shared(x, y, n) reduction(+:sum) schedule(runtime)
#else
#pragma omp parallel for default(none) shared(x, y, n) reduction(+:sum) schedule(runtime)
#endif
        for (int i = 0; i < n; ++i) {
            y[i] = x[i] * x[i];
            sum += y[i];
        }
    } else {
#if ENABLE_SIMD
#pragma omp simd reduction(+:sum)
#endif
        for (int i = 0; i < n; ++i) {
            y[i] = x[i] * x[i];
            sum += y[i];
        }
    }
    return sum;
}

static int integer(const char* text, int maximum) {
    std::size_t end = 0;
    const std::string s(text);
    const long long value = std::stoll(s, &end);
    if (end != s.size() || value < 1 || value > maximum)
        throw std::invalid_argument("intero fuori intervallo");
    return static_cast<int>(value);
}

int main(int argc, char** argv) {
    try {
        if (argc != 4 || (std::string(argv[1]) != "seq" &&
                          std::string(argv[1]) != "omp")) {
            std::cerr << "Uso: omp_demo seq|omp n(1..100000000) ripetizioni(1..1000)\n";
            return 2;
        }
        const bool parallel = std::string(argv[1]) == "omp";
        const int n = integer(argv[2], 100000000);
        const int repetitions = integer(argv[3], 1000);
        std::vector<double> x(n), y(n);
        double expected = 0.0;
        for (int i = 0; i < n; ++i) {
            x[i] = static_cast<double>(i % 101);
            expected += x[i] * x[i];
        }
        int threads = 1;
        if (parallel) {
#pragma omp parallel default(none) shared(threads)
            {
#pragma omp single
                threads = omp_get_num_threads();
            }
        }
        const char* env = std::getenv("OMP_SCHEDULE");
        const std::string schedule = parallel ? (env ? env : "runtime-default") : "none";
        std::cout << "mode,n,simd,threads,schedule,rep,seconds,checksum,correct\n";
        for (int rep = -2; rep < repetitions; ++rep) { // due warm-up esclusi
            const double start = omp_get_wtime();
            const double sum = kernel(x.data(), y.data(), n, parallel);
            const double seconds = omp_get_wtime() - start;
            bool correct = sum == expected;
            for (int i = 0; i < n; ++i)
                correct = correct && y[i] == x[i] * x[i];
            if (!correct) {
                std::cerr << "Validazione fallita\n";
                return 1;
            }
            if (rep >= 0)
                std::cout << (parallel ? "omp" : "seq") << ',' << n << ','
                          << ENABLE_SIMD << ',' << threads << ','
                          << std::quoted(schedule) << ',' << rep << ','
                          << std::setprecision(17) << seconds << ',' << sum << ",1\n";
        }
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 2;
    }
}
