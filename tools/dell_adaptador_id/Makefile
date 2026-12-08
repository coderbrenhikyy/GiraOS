all: teste hex
teste: ; gcc -std=c11 -Wall -Wextra -Werror teste_host.c -o teste_host && ./teste_host
hex:
	for w in 45 65 90; do avr-gcc -mmcu=atmega328p -DF_CPU=16000000UL -DWATTS=$$w -Os -std=gnu11 -Wall -Wextra -Werror dell_id_avr.c -o dell_id_$${w}W.elf && avr-objcopy -O ihex dell_id_$${w}W.elf dell_id_$${w}W.hex && rm dell_id_$${w}W.elf; done
