#include "nx8_panel/nx8_survey.h"

/* One poll proves nothing: during enrolment the panel probes every address in
 * turn, so a single hit would make the whole bus look occupied. A keypad under
 * supervision is polled repeatedly. */
#define MIN_POLLS 2

void nx8_survey_reset(nx8_survey_t *survey) {
    for (int i = 0; i < NX8_ADDR_COUNT; i++) {
        survey->polls[i] = 0;
        survey->answers[i] = 0;
    }
    survey->pending = -1;
}

int nx8_addr_index(uint8_t addr) {
    if (addr < NX8_ADDR_FIRST) return -1;
    if ((addr - NX8_ADDR_FIRST) % NX8_ADDR_STEP) return -1;

    int index = (addr - NX8_ADDR_FIRST) / NX8_ADDR_STEP;
    return index < NX8_ADDR_COUNT ? index : -1;
}

void nx8_survey_saw_poll(nx8_survey_t *survey, uint8_t addr) {
    int index = nx8_addr_index(addr);

    survey->pending = index;
    if (index < 0) return;
    if (survey->polls[index] < 0xff) survey->polls[index]++;
}

void nx8_survey_saw_reply(nx8_survey_t *survey) {
    int index = survey->pending;

    survey->pending = -1;
    if (index < 0) return;
    if (survey->answers[index] < 0xff) survey->answers[index]++;
}

void nx8_survey_saw_other(nx8_survey_t *survey) { survey->pending = -1; }

nx8_addr_state_t nx8_survey_state(const nx8_survey_t *survey, uint8_t addr) {
    int index = nx8_addr_index(addr);

    if (index < 0 || survey->polls[index] < MIN_POLLS) return NX8_ADDR_FREE;
    return survey->answers[index] ? NX8_ADDR_TAKEN : NX8_ADDR_ORPHANED;
}

uint8_t nx8_survey_choose(const nx8_survey_t *survey, uint8_t preferred) {
    /*
     * Keep what we already have unless somebody else has taken it. An orphaned
     * slot that matches our own address is us -- the panel still supervises it
     * and nothing answered while we were listening -- so reclaiming it is both
     * correct and the only way to avoid stranding a phantom keypad.
     */
    if (preferred && nx8_survey_state(survey, preferred) != NX8_ADDR_TAKEN) return preferred;

    /* Otherwise the first slot nobody is using. An address that is orphaned but
     * not ours is left alone: claiming it would silence a genuine fault on
     * somebody else's keypad. */
    for (int i = 0; i < NX8_ADDR_COUNT; i++) {
        uint8_t addr = nx8_addr_from_index(i);
        if (nx8_survey_state(survey, addr) == NX8_ADDR_FREE) return addr;
    }
    return 0;
}

bool nx8_survey_due(int64_t now_us, int64_t last_polled_us, int64_t last_survey_us,
                    bool bus_alive, bool others_polled, int64_t unpolled_us,
                    int64_t resurvey_gap_us) {
    /* A quiet bus is a panel that is off, not a keypad that has been dropped. */
    if (!bus_alive || !others_polled) return false;

    /* Note the absence of a zero check here. The caller seeds last_polled_us
     * with the boot time; treating zero as "long ago" is what made a device
     * re-survey five seconds after every restart. */
    if (now_us - last_polled_us < unpolled_us) return false;

    if (last_survey_us && now_us - last_survey_us < resurvey_gap_us) return false;
    return true;
}
