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
    const note = document.getElementById("txt");
    const title = document.getElementById("headtitle");
    const fold = document.getElementById("fold");
    const smaller = document.getElementById("smaller");
    const larger = document.getElementById("larger");
    const api = window.sankore;
    const min = 12, max = 96;
    let size = 24;
    if (api && api.async) {
        const html = await api.async.preference("noteText", "");
        size = parseInt(await api.async.preference("fontSize", size), 10) || size;
        if (html) {
            // Old notes contain divs and line breaks. Keep their layout but
            // never execute markup when loading a saved whiteboard.
            const source = document.createElement("template");
            source.innerHTML = html;
            for (const el of source.content.querySelectorAll("*")) {
                if (["SCRIPT", "STYLE", "IFRAME", "OBJECT"].includes(el.tagName)) el.remove();
                else if (["DIV","P","BR","B","I","U","STRONG","EM"].includes(el.tagName)) {
                    for (const name of el.getAttributeNames()) el.removeAttribute(name);
                } else el.replaceWith(...el.childNodes);
            }
            note.replaceChildren(source.content);
        }
    }

    function setSize(value) {
        size = Math.max(min, Math.min(max, value));
        smaller.disabled = size <= min;
        larger.disabled = size >= max;
        note.style.fontSize = size + "px";
    }
    function adjust(delta) {
        setSize(size + delta);
        if (api) api.setPreference("fontSize", size);
        note.focus();
    }
    smaller.onclick = () => adjust(-3);
    larger.onclick = () => adjust(3);
    fold.onclick = () => {
        const first = note.innerText.trim().split("\n")[0];
        const closed = document.getElementById("ubwidget").classList.toggle("folded");
        title.textContent = closed && first ? first : "便签";
        fold.title = closed ? "展开便签" : "收起便签";
        fold.textContent = closed ? "+" : "−";
        fold.setAttribute("aria-expanded", String(!closed));
        if (!closed) note.focus();
    };
    note.addEventListener("input", () => {
        if (note.innerHTML === "<br>") note.replaceChildren();
        if (api) api.setPreference("noteText", note.innerHTML);
    });
    setSize(size);
    note.focus();
}
window.addEventListener("load", init, {once: true});
