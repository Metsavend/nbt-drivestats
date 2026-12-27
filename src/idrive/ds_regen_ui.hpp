/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

namespace ds_regen_ui {

// Match the numeric regen_state field from the RAM snapshot. This is
// independent of the last action result and never inferred from soot mass.
enum State { UNKNOWN_STATE, INACTIVE_STATE, REQUESTED_STATE, ACTIVE_STATE, BLOCKED_STATE, INTERRUPTED_STATE };

inline const char* status(int state, bool et) {
    switch (state) {
    case INACTIVE_STATE: return et?"EI TOIMU":"INACTIVE";
    case REQUESTED_STATE: return et?"OOTEL":"REQUESTED";
    case ACTIVE_STATE: return et?"AKTIIVNE":"ACTIVE";
    case BLOCKED_STATE: return et?"BLOKEERITUD":"BLOCKED";
    case INTERRUPTED_STATE: return et?"KATKESTATUD":"INTERRUPTED";
    default: return "--";
    }
}

// The first four codes also identify toolbar text resources.
enum Notice {
    REQUEST=330, CONFIRM, PENDING, UNSUPPORTED,
    ACCEPTED, REJECTED, BLOCKED, ACTIVE, NOT_PARKED, STALE, UNKNOWN,
    FAULT, UNAVAILABLE, LOW_FUEL, WAITING, CANCELLED
};

// Only a second deliberate activation of the filter button can return true.
// No timer, refresh or navigation event can submit a request.
struct Button {
    long long armedAt, sentAt, until;
    int result;
    enum { MIN_MS=1000, WINDOW_MS=8000, TIMEOUT_MS=30000 };

    void finish(long long now, int outcome) {
        armedAt=sentAt=0;
        result=outcome;
        until=now+10000;
    }
    void cancel() { armedAt=0; }
    void tick(long long now, bool visible, int block) {
        if (!visible) cancel();
        if (armedAt && block) finish(now,block);
        if (armedAt && (now<armedAt || now-armedAt>WINDOW_MS)) finish(now,CANCELLED);
        if (sentAt && (now<sentAt || now-sentAt>TIMEOUT_MS)) finish(now,UNKNOWN);
        if (result && now>=until) result=0;
    }
    bool press(long long now, bool visible, int block) {
        tick(now,visible,block);
        if (!visible || now<=0 || sentAt || result) return false;
        if (block) { finish(now,block); return false; }
        if (!armedAt) { armedAt=now; return false; }
        if (now-armedAt<MIN_MS) return false;
        armedAt=0;
        sentAt=now;
        return true;
    }
    int notice() const { return sentAt?PENDING:armedAt?CONFIRM:result; }
};

// The embedded card font uses ASCII. The iDrive text models use UTF-8.
inline const char* heading(int code, bool et) {
    switch (code) {
    case CONFIRM: return et ? "Taotleda DPF-i regeneratsiooni?" : "Request DPF regeneration on a drive?";
    case PENDING: return et ? "Kontrollin taotlust..." : "Checking regeneration request...";
    case ACCEPTED: return et ? "Taotlus on kinnitatud" : "Regeneration request accepted";
    case WAITING: return et ? "Taotlus on juba ootel" : "Regeneration already requested";
    case ACTIVE: return et ? "Regeneratsioon on aktiivne" : "Regeneration already active";
    case BLOCKED: return et ? "Regeneratsioon on blokeeritud" : "Regeneration blocked by engine";
    case REJECTED: return et ? "Mootor keeldus taotlusest" : "Request declined by engine";
    case NOT_PARKED: return et ? "Pargi auto enne taotlust" : "Park before requesting regeneration";
    case STALE: return et ? "Vajalikud andmed puuduvad" : "Current vehicle data unavailable";
    case FAULT: return et ? "Kontrolli mootori veakoode" : "Check engine fault codes";
    case LOW_FUEL: return et ? "Tangi enne uut taotlust" : "Fuel level too low";
    case UNSUPPORTED: return et ? "Mootor ei ole toetatud" : "Request unavailable for this engine";
    case UNAVAILABLE: return et ? "Teenus pole saadaval" : "Service unavailable";
    case CANCELLED: return et ? "Kinnituse aeg sai otsa" : "Confirmation expired";
    default: return et ? "Taotluse tulemus teadmata" : "Request result unknown";
    }
}
inline const char* detail(int code, bool et) {
    switch (code) {
    case CONFIRM: return et ? "Kinnita 8 s jooksul sama nupuga. Loobu nupuga BACK."
                            : "Press again within 8 s to confirm. Back cancels.";
    case PENDING: return et ? "Oota mootori juhtploki vastust." : "Waiting for engine controller.";
    case WAITING: case ACCEPTED:
        return et ? "Algusaja valib mootori juhtplokk." : "The engine controller decides when to start.";
    case ACTIVE: case BLOCKED: case REJECTED: case UNKNOWN:
        return et ? "Kontrolli olekut enne uut taotlust." : "Check the status before making another request.";
    default: return et ? "Taotlust ei saadetud." : "No request sent.";
    }
}
}
