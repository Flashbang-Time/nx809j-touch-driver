CC ?= cc
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -O2

protocol_tests: protocol_tests.c ../protocol/syna_tcm.c ../protocol/syna_hid.c
	$(CC) $(CFLAGS) -I../protocol $^ -o $@

controller_tests: controller_tests.c ../driver/controller.c ../protocol/syna_tcm.c ../protocol/syna_hid.c
	$(CC) $(CFLAGS) -I../protocol controller_tests.c ../protocol/syna_tcm.c ../protocol/syna_hid.c -o $@

gpio_tests: gpio_tests.c ../driver/geni.c
	$(CC) $(CFLAGS) gpio_tests.c -o $@

test: protocol_tests controller_tests gpio_tests
	./protocol_tests
	./controller_tests
	./gpio_tests

clean:
	rm -f protocol_tests controller_tests gpio_tests
