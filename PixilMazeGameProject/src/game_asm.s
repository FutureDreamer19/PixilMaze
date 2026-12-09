@ game_asm.s
@ ARM Cortex M4 assembly functions for Pixil Maze: Dungeons Escape
@ Handles the Health Manager, Honor Manager, combat damage math, and puzzle code checks

    .syntax unified
    .cpu cortex-m4
    .fpu softvfp
    .thumb

    .section .text

@ Health System Manager (State 11)
@ Inputs: r0 = current health, r1 = change amount (positive for heal, negative for damage)
@ Output: r0 = updated health clamped between 0 and 100
    .global asm_health_manager
    .type asm_health_manager, %function
asm_health_manager:
    adds    r0, r0, r1          /* add the health change to current health */
    cmp     r0, #0              /* check if health dropped below 0 */
    bge     check_hp_max        /* if 0 or above, check the upper limit */
    movs    r0, #0              /* clamp to 0 so health does not go negative */
    bx      lr                  /* return 0 in r0 */

check_hp_max:
    cmp     r0, #100            /* check if health went over 100 */
    ble     hp_done             /* if 100 or less, keep the value */
    movs    r0, #100            /* clamp to 100 so healing cannot exceed max */

hp_done:
    bx      lr                  /* return final health in r0 */

@ Honor System Manager (State 12)
@ Inputs: r0 = current honor, r1 = honor change from player decision
@ Output: r0 = updated honor clamped between negative 10 and 10
    .global asm_honor_manager
    .type asm_honor_manager, %function
asm_honor_manager:
    adds    r0, r0, r1          /* add the honor change to current honor */
    cmp     r0, #-10            /* check if honor dropped below negative 10 */
    bge     check_honor_max     /* if negative 10 or above, check the upper limit */
    mvn     r0, #9              /* load negative 10 into r0 using bitwise not of 9 */
    bx      lr                  /* return negative 10 in r0 */

check_honor_max:
    cmp     r0, #10             /* check if honor went over 10 */
    ble     honor_done          /* if 10 or less, keep the value */
    movs    r0, #10             /* clamp to 10 max */

honor_done:
    bx      lr                  /* return final honor in r0 */

@ Combat Damage Calculator
@ Inputs: r0 = base damage, r1 = is_hard (1 for Hard), r2 = is_fighter (1 for Fighter)
@ Output: r0 = scaled damage with a minimum of 5
    .global asm_calc_damage
    .type asm_calc_damage, %function
asm_calc_damage:
    cmp     r1, #1              /* check if the player picked Hard mode */
    bne     check_fighter       /* skip extra damage if playing Easy */
    adds    r0, r0, #5          /* add 5 extra damage on Hard mode */

check_fighter:
    cmp     r2, #1              /* check if the player is a Fighter */
    bne     check_min_dmg       /* skip damage reduction if Scout */
    subs    r0, r0, #5          /* Fighter class takes 5 less damage */

check_min_dmg:
    cmp     r0, #5              /* make sure every hit still deals at least 5 damage */
    bge     dmg_done            /* keep damage if it is 5 or higher */
    movs    r0, #5              /* floor damage at 5 */

dmg_done:
    bx      lr                  /* return final damage in r0 */

@ Puzzle Answer Checker
@ Inputs: r0 = player entered number, r1 = expected right answer
@ Output: r0 = 1 if they match, 0 if they do not match
    .global asm_verify_code
    .type asm_verify_code, %function
asm_verify_code:
    cmp     r0, r1              /* compare player input to the expected answer */
    beq     code_match          /* branch if both numbers are equal */
    movs    r0, #0              /* return 0 for wrong answer */
    bx      lr                  /* go back to caller */

code_match:
    movs    r0, #1              /* return 1 for right answer */
    bx      lr                  /* go back to caller */
