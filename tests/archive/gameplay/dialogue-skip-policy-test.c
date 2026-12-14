#include <assert.h>
#include <stdint.h>
#include <stdio.h>
typedef uint32_t u32;
#include "../runtime/menu/dialogue_skip_policy.h"
int main(void){
    DialogueSkip s={0};
    dialogue_skip_request(&s,10,0);assert(!s.active);
    assert(!dialogue_skip_step(&s,11,1,1,0,1,1));
    dialogue_skip_request(&s,20,1);
    assert(!dialogue_skip_step(&s,21,1,1,0,0,1));
    assert(dialogue_skip_step(&s,22,1,1,0,1,1));
    assert(!dialogue_skip_step(&s,23,1,1,0,1,1));
    dialogue_skip_request(&s,100,1);assert(s.started==20&&s.pages==1);
    assert(dialogue_skip_step(&s,101,1,1,0,1,2));
    assert(dialogue_skip_step(&s,102,1,1,0,1,3));
    assert(!dialogue_skip_step(&s,103,1,1,1,1,4)&&!s.active);
    assert(!dialogue_skip_step(&s,104,1,1,0,1,5)); /* Later conversation. */
    dialogue_skip_request(&s,200,1);
    assert(!dialogue_skip_step(&s,201,0,1,0,1,1)&&!s.active);
    dialogue_skip_request(&s,200,1);
    assert(!dialogue_skip_step(&s,201,1,0,0,1,1)&&!s.active);
    dialogue_skip_request(&s,0xfffffff0u,1);
    assert(dialogue_skip_step(&s,5,1,1,0,1,1));
    assert(!dialogue_skip_step(&s,0xfffffff0u+30000u,1,1,0,1,2)&&!s.active);
    dialogue_skip_request(&s,0,1);
    for(u32 i=0;i<128;++i)assert(dialogue_skip_step(&s,i,1,1,0,1,i));
    assert(!dialogue_skip_step(&s,129,1,1,0,1,129)&&!s.active);
    puts("Dialogue skip: sequence completion, later-dialogue isolation, duplicate input, camera waits, owner loss, timeout/wrap and page bound passed");
}
