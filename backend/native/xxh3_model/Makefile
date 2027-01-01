# xxh3_model — deterministic C core (C11, no third-party deps)
CC = gcc
CFLAGS = -O2 -Wall -Wextra -std=c11 -D_POSIX_C_SOURCE=200809L -D_GNU_SOURCE
PICFLAGS = -fPIC
LDLIBS = -lm

LIB = libxxh3_model.so
BUILDER = xxh3_model_builder
TESTBIN = test_xxh3_model
TESTMODEL = test_model.bin

all: $(LIB) $(BUILDER)

$(LIB): xxh3_model.h xxh3_model.c
	$(CC) $(CFLAGS) $(PICFLAGS) -shared -DXXH3_MODEL_IMPLEMENTATION xxh3_model.c -o $@ $(LDLIBS)

$(BUILDER): xxh3_model.h xxh3_model_builder.c
	$(CC) $(CFLAGS) xxh3_model_builder.c -o $@

$(TESTBIN): xxh3_model.h test_xxh3_model.c $(LIB)
	$(CC) $(CFLAGS) test_xxh3_model.c -L. -lxxh3_model -Wl,-rpath,'$$ORIGIN' -o $@ $(LDLIBS)

# Tiny deterministic model used by the test suite.
$(TESTMODEL): $(BUILDER)
	printf 'the 1000\ncat 120\nhat 80\nmat 60\ndog 100\nsat 70\non 500\na 900\nlog 50\nbrown 40\nfox 30\nquick 20\njumped 15\nover 10\nlazy 12\n' > test_dict.txt
	printf 'a hat a hat a hat sat on the mat a cat sat on the log the cat sat on the mat the dog sat on the log a hat sat on the mat\n' > test_corpus.txt
	./$(BUILDER) -d test_dict.txt -o $@ test_corpus.txt

# Full model from the repository dictionary plus any corpus files passed via CORPUS.
model: $(BUILDER)
	./$(BUILDER) -d ../wrt/dict/dictionary.txt -o model.bin $(CORPUS)

model.bin: $(BUILDER)
	./$(BUILDER) -d ../wrt/dict/dictionary.txt -o $@ $(CORPUS)

test: $(TESTBIN) $(TESTMODEL)
	./$(TESTBIN) $(TESTMODEL)

standalone: xxh3_model.h
	python3 bundle.py

clean:
	rm -f $(LIB) $(BUILDER) $(TESTBIN) $(TESTMODEL) test_dict.txt test_corpus.txt *.o
	rm -rf dist

.PHONY: all test standalone clean model
