#include "vote.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>

static void report(Vote *v, int id, int on)
{
    uint8_t addr[] = {id,1,2,3,4,0xc0};
    uint8_t data[] = {2,1,6,11,9,'N','u','l','t','r','a','0'+on,'0','9','9',
                      15,255,0x30,0,2,0x8d,0x83,0,0,0,0xc0,4,3,2,1,id};
    observe(v, 1, addr, data, sizeof data);
}
int main(void)
{
    Vote v = {0};
    assert(!complete(&v));
    report(&v,1,2);
    assert(!v.count);
    report(&v,1,0);
    report(&v,1,1);
    Peer *p = &v.peers[0];
    assert(v.count == 1 && p->on && start_attempt(&v,p));
    confirm(&v,p);
    assert(complete(&v) && !start_attempt(&v,p));
    p->seen = false; // A silent follow-up scan cannot signal success.
    assert(!complete(&v) && !start_attempt(&v,p));
    report(&v,1,1); // advertised state disagrees with earlier readback
    assert(!complete(&v) && p->attempts == 1);
    assert(start_attempt(&v,p));
    report(&v,1,0); // switch changed despite a lost write response
    assert(complete(&v) && p->attempts == 2);
    report(&v,2,1); // arrived only on a later scan
    assert(v.count == 2 && !complete(&v));
    v.read_only = true;
    assert(!start_attempt(&v,p) && start_attempt(&v,&v.peers[1]));
    confirm(&v,&v.peers[1]);
    assert(complete(&v) && v.peers[1].on);

    for (int n = 1; n <= MAX_PEERS; n++) {
        for (int on = 0; on <= n; on++) {
            for (int target = 0; target <= 1; target++) {
                v = (Vote){.target=target};
                int tries = 0;
                for (int pass = 0; pass < MAX_ATTEMPTS + 2; ++pass) {
                    for (int j = 0; j < n; j++) report(&v,j,j<on);
                    for (int j = 0; j < n; j++) {
                        bool attempt = start_attempt(&v, &v.peers[j]);
                        assert(attempt == (pass < MAX_ATTEMPTS && (j<on) != target));
                        if (attempt) tries++;
                    }
                }
                assert(tries == MAX_ATTEMPTS*(target ? n-on : on));
                assert(complete(&v) == (tries == 0));
            }
        }
    }
    report(&v,MAX_PEERS,1);
    assert(v.overflow && !complete(&v) && !start_attempt(&v,&v.peers[0]));
    uint8_t junk[31] = {255};
    for (size_t i=0; i<=sizeof junk; i++) observe(&v,1,junk,junk,i);
    Handles h = {0};
    uint8_t pair[] = {1,0,0x0e,2,1,0x19,0xed,0x82,0xae,0xed,0x21,0x4c,0x9d,
                      0x41,0x45,0x22,0x8e,0x41,0xfe,0,0};
    find_handles(&h,pair,20,21);
    assert(!h.relay);
    find_handles(&h,pair,21,21);
    pair[17]=0x45;
    pair[3]=8;
    find_handles(&h,pair,21,21);
    assert(h.relay == 258 && h.password == 264);
    puts("Target, retry and handle tests passed");
}
