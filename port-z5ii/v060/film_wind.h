// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { WIND_OFF, WIND_TRACE, WIND_CHECK };
enum { W_PRESS, W_START, W_END, W_A, W_B, W_TIMER, W_COUNT, W_RESULT, W_MARKS };
typedef struct {
    _Atomic uint64_t us[W_MARKS];
    _Atomic unsigned down, errors, variant, state, shutter, subtype, release, silent;
    _Atomic unsigned manager,voice,d8,apl,video,mode,exposure,hsfc;
} WindTrace;
_Static_assert(offsetof(WindTrace,down)==64 && offsetof(WindTrace,silent)==92 &&
               sizeof(WindTrace)==128,"U243 mailbox layout");

enum WindWhy {
    W_OK, W_DISABLED, W_KILL, W_MEDIA, W_POWER, W_WAV, W_ORDER, W_ERROR,
    W_MODE, W_AUDIO, W_UNCALIBRATED, W_NO_PRIORITY, W_LATE, W_PINNED
};
enum { WIND_PCM=134400, WIND_FILE=44+WIND_PCM };
typedef struct {
    uint32_t manager, voice, d8, apl;
} WindAudio;
typedef struct {
    uint32_t epoch, shot, percent;
    bool enabled, kill, attached, awake, safe, emulora, single, silent, video, playback;
    WindAudio audio;
} WindGate;
enum WindWhy wind_gate(const WindGate *g);
enum WindWhy wind_candidate(const WindTrace *t, uint64_t marks[W_MARKS]);
/* The aligned resident lease spans WIND_FILE bytes, even with mono input.
 * Success leaves attenuated interleaved stereo PCM at offset zero. */
unsigned wind_decode(uint8_t *file, unsigned size, uint32_t expected_crc,
                     unsigned before, unsigned after);

// Single worker, non-reentrant. Only the offline adapter has an exclusive
// backend. P0's read-only idle words cannot grant such a lease.
enum { W_CFG=0x42030103, W_DESC=0x42030109, W_START_APL=0x42030105, W_STOP=0x42030107 };
enum WindPhase { W_IDLE, W_CONFIG, W_DESCRIBE, W_STARTING, W_PLAY, W_STOPPING, W_HOLD };
typedef struct {
    uint64_t link[3], ack, id, params, cookie;
    uint64_t data[7];
} WindMessage;
_Static_assert(offsetof(WindMessage,id)==32 && offsetof(WindMessage,data)==56,"AUDIOAPL ABI");
typedef struct {
    WindMessage msg[4];
    uint64_t generation, submit_us, complete_us, deadline;
    uintptr_t pcm, ack, segment;
    uint32_t length, epoch, shot;
    enum WindPhase phase;
    bool cancel;
} WindOwner;
// Semantic IDs only. Never cast a raw selector or a property into these.
enum WindShutter { W_UNKNOWN, W_MECHANICAL, W_EFCS, W_ELECTRONIC };
enum WindEndpoint { W_UNPROVEN, W_REAR_SETTLED, W_READOUT_DONE };
typedef struct {
    uint64_t generation, start_us, end_us, close_us, start_bound_us;
    uint32_t epoch, shot, minimum_us, errors;
    enum WindShutter shutter;
    enum WindEndpoint endpoint;
    uintptr_t pcm, ack, segment;
    unsigned length;
    bool exclusive, calibrated;
} WindRequest;
enum WindWhy wind_begin(WindOwner *,const WindGate *,const WindRequest *,uint64_t now);
WindMessage *wind_pending(WindOwner *owner,const WindGate *,uint64_t now);
bool wind_reply(WindOwner *,uint64_t generation,unsigned id,bool ok,uint64_t now);
bool wind_cancel(WindOwner *,uint64_t generation);
bool wind_segment(WindOwner *,uint64_t generation,uintptr_t pcm,unsigned length);
bool wind_retire(WindOwner *,uint64_t generation,unsigned joint_fence);
