// The stock activity templates populate their toolbar either on DOM ready
// or after the lesson's saved parameters arrive over the Qt channel.
function styleActivity(css, label) {
    if (document.getElementById("ob-teaching-controls")) return;
    const sheet = document.createElement("style");
    sheet.id = "ob-teaching-controls";
    sheet.textContent = css;
    document.head.appendChild(sheet);

    const controls = [
        ["#toolbar .title, #wgt_name", label],
        ["#toolbar [role=edit] span, #wgt_edit", "编辑"],
        ["#toolbar [role=view] span, #wgt_display", "作答"],
        ["#toolbar [role=reload] span, #wgt_reload", "重置"],
        ["#toolbar [role=help] span, #wgt_help", "帮助"]
    ];
    function localize() {
        for (const [selector, title] of controls) {
            const element = document.querySelector(selector);
            if (!element || element.childElementCount) continue;
            if (element.textContent.trim() !== title) element.textContent = title;
        }
    }
    localize();
    if (!document.querySelector("#toolbar .title, #wgt_name")) {
        const host = document.querySelector("#toolbar") || document.body;
        const observer = new MutationObserver(() => {
            localize();
            if (document.querySelector("#toolbar [role=edit], #wgt_edit")) observer.disconnect();
        });
        observer.observe(host, {childList: true, subtree: true});
        setTimeout(() => observer.disconnect(), 5000);
    }
}
