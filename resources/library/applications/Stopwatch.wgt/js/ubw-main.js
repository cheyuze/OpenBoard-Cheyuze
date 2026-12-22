/*
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

"use strict";

async function init() {
    const toggle = document.getElementById("pausebutton");
    const reset = document.getElementById("resetbutton");
    const progress = document.getElementById("progress");
    const keys = ["hours", "minutes", "seconds"];
    const units = ["时", "分", "秒"];
    const factors = [3600, 60, 1];
    const digits = [];
    let left = 0, duration = 0, deadline = 0;
    let timer = 0, repeat = 0, partial = 0;

    function render() {
        digits.forEach((digit, index) => {
            const value = String(Math.floor(left / factors[index]) % 60).padStart(2, "0");
            if (digit.textContent !== value) {
                digit.textContent = value;
                if (window.sankore) window.sankore.setPreference(keys[index], value);
            }
        });
        toggle.disabled = left === 0;
        toggle.textContent = deadline ? "暂停" : left && left < duration ? "继续" : "开始";
        document.body.classList.toggle("ending", left > 0 && left <= 5);
        progress.style.transform = "scaleX(" + (duration ? left / duration : 0) + ")";
    }

    function stop() {
        clearTimeout(timer);
        partial = 0;
        deadline = 0;
    }

    function adjust(index, delta) {
        stop();
        const factor = factors[index];
        const current = Math.floor(left / factor) % 60;
        left += ((current + delta + 60) % 60 - current) * factor;
        duration = left;
        render();
    }

    function cancelRepeat() {
        clearTimeout(repeat);
    }

    function step(index, delta) {
        const button = document.createElement("button");
        button.type = "button";
        button.className = delta > 0 ? "step" : "step down";
        button.title = (delta > 0 ? "增加" : "减少") + units[index];
        button.setAttribute("aria-label", button.title);
        button.addEventListener("pointerdown", event => {
            if (event.button !== 0 || !event.isPrimary) return;
            button.setPointerCapture(event.pointerId);
            cancelRepeat();
            adjust(index, delta);
            repeat = setTimeout(function increment() {
                adjust(index, delta);
                repeat = setTimeout(increment, 150);
            }, 420);
        });
        button.addEventListener("lostpointercapture", cancelRepeat);
        button.addEventListener("pointerup", cancelRepeat);
        button.addEventListener("pointercancel", cancelRepeat);
        button.addEventListener("click", event => {
            if (event.detail === 0) adjust(index, delta); // keyboard
        });
        return button;
    }
    window.addEventListener("blur", cancelRepeat);

    if (window.sankore && window.sankore.async) {
        for (const [index, key] of keys.entries()) {
            const saved = Number(await window.sankore.async.preference(key, "00"));
            if (Number.isInteger(saved) && saved >= 0 && saved < 60)
                left += saved * factors[index];
        }
    }
    duration = left;
    keys.forEach((key, index) => {
        const group = document.createElement("div");
        group.className = "unit";
        const readout = document.createElement("div");
        readout.className = "readout";
        const number = document.createElement("b");
        number.id = key;
        digits.push(number);
        const label = document.createElement("span");
        label.textContent = units[index];
        readout.append(number, label);
        group.append(step(index, 1), readout, step(index, -1));
        document.getElementById("time").append(group);
    });

    function sound(id) {
        const audio = document.getElementById(id);
        audio.currentTime = 0;
        audio.play().catch(() => {}); // a muted device must not stop the timer
    }

    // Anchor to elapsed time rather than accumulating event-loop delays.
    function tick() {
        const remaining = Math.max(0, deadline - performance.now());
        const seconds = Math.ceil(remaining / 1000);
        if (seconds !== left) {
            left = seconds;
            if (left === 0) {
                stop();
                sound("audio2");
            } else if (left <= 5) {
                sound("audio1");
            }
        }
        render();
        if (left > 0) timer = setTimeout(tick, remaining - (left - 1) * 1000 + 1);
    }

    toggle.addEventListener("click", () => {
        if (deadline) {
            const remaining = Math.max(0, deadline - performance.now());
            stop();
            partial = remaining;
            render();
        } else if (left > 0) {
            deadline = performance.now() + (partial || left * 1000);
            if (!partial && left <= 5) sound("audio1");
            tick();
        }
    });
    reset.addEventListener("click", () => {
        stop();
        cancelRepeat();
        left = duration = 0;
        render();
    });
    if (window.widget && window.widget.onremove)
        window.widget.onremove.connect(() => { stop(); cancelRepeat(); });
    render();
}

init();
