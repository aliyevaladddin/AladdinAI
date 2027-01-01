# NOTICE: This file is protected under RCF-PL
CC = gcc
# _GNU_SOURCE: struct ucred / SO_PEERCRED for the socket peer check in aladdin_term.c
CFLAGS = -O2 -Wall -Wextra -std=c11 -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE -D_GNU_SOURCE
LDFLAGS = -lutil

WRT_SRCS = wrt/wrt_engine.c wrt/wrt_engine.h wrt/wrt_internal.h \
           wrt/wrt_docx.c wrt/wrt_docx.h wrt/wrt_markdown.c wrt/wrt_markdown.h \
           wrt/wrt_odt.c wrt/wrt_odt.h wrt/wrt_pptx.c wrt/wrt_pptx.h \
           wrt/wrt_check.c wrt/wrt_daemon.c wrt/wrt_files.c wrt/wrt_html.c \
           wrt/wrt_json.c wrt/wrt_tags.c wrt/wrt_util.c

TARGETS = aladdin-term aladdin-grep aladdin-log-stream wrt-engine wrt-validate

all: $(TARGETS) xxh3-model

xxh3-model:
	$(MAKE) -C xxh3_model all

model:
	$(MAKE) -C xxh3_model model

aladdin-term: aladdin_term.c aladdin_term.h
	$(CC) $(CFLAGS) aladdin_term.c -o aladdin-term $(LDFLAGS)

aladdin-grep: aladdin_grep.c
	$(CC) $(CFLAGS) aladdin_grep.c -o aladdin-grep

aladdin-log-stream: aladdin_log_stream.c
	$(CC) $(CFLAGS) aladdin_log_stream.c -o aladdin-log-stream

wrt-engine: $(WRT_SRCS)
	$(MAKE) -C wrt wrt-engine
	cp -f wrt/wrt-engine .

wrt-validate: wrt/wrt_validate.c
	$(MAKE) -C wrt wrt-validate
	cp -f wrt/wrt-validate .

test:
	$(MAKE) -C wrt test

clean:
	rm -f $(TARGETS) *.o
	$(MAKE) -C wrt clean
	$(MAKE) -C xxh3_model clean

.PHONY: all clean test wrt-engine wrt-validate xxh3-model model
