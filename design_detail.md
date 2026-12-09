the PC sends the dataset as a series of command frames, USART2 receives them by interrupt, and the board answers each frame over USART2.

USART2 Receiving works byte by byte with an interrupt:

PC ──USB──► ST-LINK chip ──UART wire (PA3, USART2 RX)──► USART2
   → interrupt for each byte → HAL_UART_RxCpltCallback puts it in rx_ring
   → main loop takes bytes from rx_ring, assembles frames, runs the command

The transfer is "stop-and-wait": the PC sends one frame, then waits for the board's reply before sending the next one.

PC                                   Board
START_UPLOAD  ──────────────────────►  erase
              ◄──────────────────────  OK
DATA (256 B)  ──────────────────────►  write + read back
              ◄──────────────────────  OK
   ... once per piece ...
FINISH        ──────────────────────►  check the whole dataset
              ◄──────────────────────  OK + CRC and size  → "verified: ..."

The board replies to every command, not only at the end. Every complete frame goes through `updater_handle()` (codec/updater.c). It does the work (erase, write, check) and always fills in a reply: OK, BUSY, BAD_STATE, BAD_ARG, plus data for STATUS and FINISH. That reply goes straight out with HAL_UART_Transmit. That's a plain blocking send: the main loop pushes the bytes out one at a time. It uses no DMA and no interrupt, which is fine because a reply is only a few bytes. 