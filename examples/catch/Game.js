/*
 * The game, and nothing of the window: what is where, and what one step of
 * time does to it.
 *
 * The world is 400 by 600 units, whatever size the window is: the form scales
 * it onto the drawing area. A basket slides along the bottom; drops and
 * hailstones fall from the top. A drop caught is a point, a hailstone caught
 * costs one of three lives, and the rain gets faster and thicker as the score
 * grows. What falls past is gone.
 *
 * **Time is real seconds, not frames.** `step(dt)` moves everything by its
 * speed times `dt`, the seconds since the last step, so the game runs at the
 * same pace on a machine that draws 30 frames a second and one that draws 144
 * -- and a step the system delayed does not slow the rain down.
 *
 * `random` is handed in: `Math.random` in play, and a fixed sequence in the
 * self-test, which is how a game of chance can be tested at all.
 */
"use strict";

const WORLD_W = 400;
const WORLD_H = 600;
const BASKET_W = 70;
const BASKET_Y = 560;
const BASKET_SPEED = 380;          /* units a second */

class Game {

    constructor(random = Math.random) {
        this.random = random;
        this.reset();
    }

    reset() {
        this.basket = WORLD_W / 2;
        this.items  = [];             /* { x, y, hail } */
        this.score  = 0;
        this.lives  = 3;
        this.over   = false;
        this.wait   = 1;              /* seconds to the next item */
    }

    /* Faster and thicker with the score, up to a ceiling a person can play. */
    get fallSpeed()  { return Math.min(420, 150 + this.score * 6); }
    get spawnEvery() { return Math.max(0.3, 0.9 - this.score * 0.015); }

    /*
     * One step of `dt` seconds. `move` is -1, 0 or 1: the keys held down.
     * Answers what happened in it, for the window to show: `"caught"`,
     * `"hit"`, `"over"` or `""`.
     */
    step(dt, move) {
        if (this.over) return "";
        let said = "";

        this.basket = Math.max(BASKET_W / 2,
                               Math.min(WORLD_W - BASKET_W / 2,
                                        this.basket + move * BASKET_SPEED * dt));

        this.wait -= dt;
        if (this.wait <= 0) {
            this.wait += this.spawnEvery;
            this.items.push({ x: 15 + this.random() * (WORLD_W - 30), y: -10,
                              hail: this.random() < 0.3 });
        }

        const fall = this.fallSpeed * dt;
        for (const it of this.items) it.y += fall;

        /* Caught: inside the basket's mouth on the step it crosses its rim. */
        const kept = [];
        for (const it of this.items) {
            const inMouth = Math.abs(it.x - this.basket) <= BASKET_W / 2;
            if (it.y >= BASKET_Y && it.y - fall < BASKET_Y && inMouth) {
                if (it.hail) {
                    this.lives--;
                    said = "hit";
                } else {
                    this.score++;
                    if (!said) said = "caught";
                }
                continue;
            }
            if (it.y < WORLD_H + 20) kept.push(it);
        }
        this.items = kept;

        if (this.lives <= 0) {
            this.over = true;
            said = "over";
        }
        return said;
    }
}
