"use strict";
const form = document.getElementById("form");
const field = document.getElementById("qrtext");
const result = document.getElementById("result");
const message = document.getElementById("message");
const codeImage = new Image();
codeImage.id = "codediv";
codeImage.alt = "生成的二维码";
codeImage.draggable = true;

function renderCode(text) {
    // The bundled QR library expects one byte per character, not UTF-16.
    const bytes = new TextEncoder().encode(text);
    if (bytes.length > 2300) throw new RangeError("QR data too large");
    const qr = new QRCode(-1, QRErrorCorrectLevel.M);
    qr.addData(String.fromCharCode(...bytes));
    qr.make();
    const modules = qr.getModuleCount();
    const unit = Math.ceil(640 / (modules + 8));
    const canvas = document.createElement("canvas");
    canvas.width = canvas.height = (modules + 8) * unit;
    const ctx = canvas.getContext("2d");
    ctx.fillStyle = "white";
    ctx.fillRect(0,0,canvas.width,canvas.height);
    ctx.fillStyle = "black";
    for (let y = 0; y < modules; ++y)
        for (let x = 0; x < modules; ++x)
            if (qr.isDark(y,x)) ctx.fillRect((x + 4)*unit, (y + 4)*unit, unit, unit);
    return canvas.toDataURL();
}

form.addEventListener("submit", event => {
    event.preventDefault();
    const text = field.value;
    if (!text.trim()) {
        message.textContent = "请输入链接或文字";
        field.focus();
        return;
    }
    try {
        codeImage.src = renderCode(text);
        result.prepend(codeImage);
    } catch {
        message.textContent = "内容过长，请缩短后再试";
        return;
    }
    message.textContent = "";
    document.getElementById("display").textContent = text;
    form.hidden = true;
    result.hidden = false;
});

function edit() {
    result.hidden = true;
    form.hidden = false;
    field.focus();
}
document.getElementById("edit").onclick = edit;
codeImage.onclick = edit;




