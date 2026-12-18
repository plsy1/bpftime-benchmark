#include <cstdio>
#include "gpu_recstream_layout.h"
using namespace bpftime_recstream;
int main(int c, char **v) {
	unsigned long long g = strtoull(v[1], 0, 10);
	printf("BUF_OFF %llu WORD_OFF %llu cap %llu s_words %llu rec_words %llu slot_bytes %llu C_COMMITTED %llu\n",
	       (unsigned long long)BUF_OFF, (unsigned long long)WORD_OFF, (unsigned long long)geom_cap(g),
	       (unsigned long long)geom_s_words(g), (unsigned long long)geom_rec_words(g),
	       (unsigned long long)slot_bytes(geom_s_words(g) * 8), (unsigned long long)C_COMMITTED);
	unsigned long long ex = make_commit(5, geom_rec_words(g), 7);
	printf("commit(lap 5, i 7) = %llu\n", ex);
}
