#pragma once

/* Install the shared OpenAL/DirectSound mixer's desktop output device. */
void me2_audio_install(void);
/* Close the device if it was opened (tests and explicit teardown). */
void me2_audio_shutdown(void);
