# Checked SDIO interrupt operations

The checked interrupt APIs return host-command and card R5 errors.
CRC errors return `EILSEQ`; other R5 error flags return `EIO`.
The shared decoder is in `sdmmc_io_status.h`.
CMD52 reads publish their byte only after both checks succeed.

`sdmmc_intr_enable_checked(sf)` and `sdmmc_intr_disable_checked(sf)` update one IEN bit.
They preserve other functions' bits and verify the requested bit by readback.
They serialize the complete update with the host's `sc_mtx`.
A caller already holding that mutex does not acquire it again.
The existing void wrappers retain their signatures and discard the returned errno.
Direct packet I/O remains non-locking for handlers that already hold `sc_mtx`.

`sdmmc_intr_establish_checked(dev, handler, arg, name, &cookie)` registers host routing.
It changes the output cookie only after successful registration.
The first registration enables the master IEN bit before enabling the host source.
Failed registration attempts release only a master bit they attempted to acquire.
Cleanup preserves the original error, including after an uncertain write.
The function IEN bit remains the function driver's responsibility.

The registry tracks ownership of a master bit that was initially clear.
That ownership moves to a remaining handler when its owner unregisters.
The last handler disables the host source and releases only an owned master bit.
A master bit that was already enabled is preserved.
Every card update reads the current IEN byte and preserves unrelated bits.

`sdmmc_intr_disestablish_checked(cookie)` consumes a valid cookie even if card I/O fails.
It removes the handler and disables the last host route before returning that error.
Do not retry with the consumed cookie. A null cookie succeeds without work.
Registration and removal must run outside the host interrupt callback.
The registry holds `sc_mtx` while invoking handlers; those callbacks should defer work.

## Deferred card service

The card interrupt is a level. The host source is masked when it fires.
The card task acknowledges it after the handlers return.
A handler that only queues work returns while the card still asserts the line.
The host would then take the same interrupt again, many times.

Such a handler calls `sdmmc_intr_hold(cookie)`. The host source stays masked.
The deferred service calls `sdmmc_intr_release(cookie)` when it is complete.
It must first make the card stop asserting the interrupt, for example with a card mask.
The host can then drop a latched status through `card_intr_clear`.
It does this only when the releasing handler is the only one on the card.
A later card interrupt is taken. Removal of a handler also removes its hold.

## Card service and transfer completion

A host can mask the card signal while the SD/MMC task runs the function handlers.
Commands from those handlers must preserve that mask until the task acknowledges the card.
The [Allwinner host](../../../arch/arm/sunxi/sunxi_mmc.c) also collects CMD53 completion with the data interrupt.
It still waits for a late command and for receive DMA. A response timeout ends the data wait.

The same host polls short SDIO commands. These are CMD52 and a one-block CMD53 of 32 bytes or less.
The controller interrupt is off during the poll, which lasts 40 microseconds at most.
A slow or failed command then completes through the interrupt.
This removes an interrupt, a wakeup and often an IPI from each register access.
Frame transfers and memory commands keep the interrupt.
[The host test](../../../arch/arm/sunxi/tests/sunxi-mmc-dma.py) runs the command path with a simulated controller.

## Checks

`ember/tools/sdmmc-irq-contract.py SOURCE OUTPUT` tests the production functions.
Select the SDK Python and `HOST_CC` explicitly.
The test covers R5 errors, unchanged outputs, IEN ownership, allocation failures,
uncertain writes, shared routing and teardown errors.
The RTW SDIO and diagnostic contracts also exercise the shared R5 decoder.
These checks do not prove physical interrupt delivery.
