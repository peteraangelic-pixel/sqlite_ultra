#include <stdio.h>
#include <time.h>
#include <stdint.h>
#include <immintrin.h> // Biblioteka dla AVX2

typedef uint32_t u32;

int main() {
    unsigned char header[128] __attribute__((aligned(32)));
    for(int i=0; i<128; i++) header[i] = 0x81; 
    for(int i=0; i<128; i+=2) header[i+1] = 0x01; // Varinty 2-bajtowe

    volatile u32 val;
    printf("Uruchamiam benchmark SIMD (AVX2)...\n");
    clock_t start = clock();

    for(int i=0; i<100000000; i++) {
        // --- TO JEST NASZA OPTYMALIZACJA ---
        __m256i data = _mm256_load_si256((__m256i*)header);
        
        // Szukamy bajtów < 0x80 (czyli tych, które kończą varint)
        // W SQLite bit 7 = 0 oznacza koniec.
        __m256i mask_bytes = _mm256_cmpeq_epi8(_mm256_and_si256(data, _mm256_set1_epi8(0x80)), _mm256_setzero_si256());
        
        // Zamieniamy na maskę bitową (32 bity)
        uint32_t termination_mask = _mm256_movemask_epi8(mask_bytes);

        // Teraz w termination_mask bity '1' pokazują gdzie kończą się varinty.
        // Wyciągamy pozycje zakończeń bez żadnego 'if'
        int pos1 = __builtin_ctz(termination_mask); // Pozycja końca 1. varinta
        termination_mask &= (termination_mask - 1); // Usuwamy pierwszy bit
        int pos2 = __builtin_ctz(termination_mask); // Pozycja końca 2. varinta
        
        // val = symulacja odczytu danych na podstawie pozycji
        val = pos1 + pos2; 
        // ----------------------------------
    }

    printf("Czas wykonania SIMD: %f s\n", (double)(clock() - start) / CLOCKS_PER_SEC);
    return 0;
}