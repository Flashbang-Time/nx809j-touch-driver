CC ?= cc
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -O2

protocol_tests: protocol_tests.c ../protocol/syna_tcm.c ../protocol/syna_hid.c
	$(CC) $(CFLAGS) -I../protocol $^ -o $@

controller_tests: controller_tests.c ../driver/controller.c ../protocol/syna_tcm.c ../protocol/syna_hid.c
	$(CC) $(CFLAGS) -I../protocol controller_tests.c ../protocol/syna_tcm.c ../protocol/syna_hid.c -o $@

gpio_tests: gpio_tests.c ../driver/geni.c
	$(CC) $(CFLAGS) gpio_tests.c -o $@

hid_tests: hid_tests.c ../driver/hid.c ../protocol/syna_tcm.c ../protocol/syna_hid.c
	$(CC) $(CFLAGS) -I../protocol hid_tests.c ../protocol/syna_tcm.c ../protocol/syna_hid.c -o $@

test: hid_tests protocol_tests controller_tests gpio_tests
	./protocol_tests
	./controller_tests
	./gpio_tests
	./hid_tests

clean:
	rm -f hid_tests protocol_tests controller_tests gpio_tests
