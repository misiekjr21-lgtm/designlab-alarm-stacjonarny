#include <assert.h>
#include <stdio.h>
#include "../main/alarm_core.h"
static void code(alarm_t *a, char user, const char *pin, int64_t now) {
    alarm_key(a,user,now);
    for (const char *p=pin;*p;p++) alarm_key(a,*p,now);
    alarm_key(a,'#',now);
}
int main(void) {
    alarm_t a;
    alarm_init(&a,0);
    code(&a,'A',USER_PINS[0],1000);
    assert(a.state==DISARMED);
    code(&a,'A',USER_PINS[0],WARMUP_MS);
    assert(a.state==EXIT_DELAY);
    alarm_tick(&a,WARMUP_MS+EXIT_MS,false);
    assert(a.state==ARMED);
    alarm_tick(&a,WARMUP_MS+EXIT_MS+1,true);
    assert(a.state==ENTRY_DELAY);
    alarm_tick(&a,WARMUP_MS+EXIT_MS+ENTRY_MS+1,false);
    assert(a.state==ALARM);
    code(&a,'B',USER_PINS[1],130000);
    assert(a.state==DISARMED && a.tries==MAX_TRIES);
    for(int i=0;i<3;i++) code(&a,'C',"00000000",140000+i);
    assert(a.state==ALARM && a.tries==0);
    code(&a,'D',ADMIN_PIN,150000);
    assert(a.state==DISARMED && a.tries==MAX_TRIES);
    alarm_key(&a,'A',160000);alarm_key(&a,'1',160000);alarm_key(&a,'2',160000);
    alarm_key(&a,'*',160000);assert(a.length==1);
    alarm_tick(&a,160000+INPUT_MS,false);assert(a.length==0 && a.user==-1);
    alarm_init(&a, 0);
    a.state = ARMED;
    code(&a, 'A', "2137", WARMUP_MS);
    assert(a.state == ARMED && !a.sleep_requested);
    alarm_init(&a, 0);
    for (const char *key = "2137#"; *key; ++key) alarm_key(&a, *key, 1);
    assert(a.state == DISARMED && a.sleep_requested && a.tries == MAX_TRIES);
    puts("PASS: warmup, arm, PIR, alarm, disarm, wrong PINs, admin, edit and timeout");
    return 0;
}
