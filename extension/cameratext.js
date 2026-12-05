// What the camera indicator says (camera.js draws it): the words for a camera in use, from the state minerva-camwatch
// publishes (org.minerva.Camera1, eyes/minerva_eyes/camwatch.py). No shell imports: it runs under plain gjs too
// (tests/camera.test.js).

const PURPOSE = {
    who: 'Recognizing who is in front of the camera',
    look: 'Looking through the camera',
    preview: 'Camera preview',
    watch: 'Watching who walks by',
    greeter: 'Greeting as the screen wakes',
};

// Known programs by their process name
const APPS = {
    'neo-camera': 'Camera',
    'snapshot': 'Snapshot',
    'gst-launch-1.0': 'gst-launch',
};

// The state camwatch sent, or an empty one for a bad or missing document
export function parseState(text) {
    try {
        const state = JSON.parse(text);
        return {active: Array.isArray(state.active) ? state.active : [], history: Array.isArray(state.history) ? state.history : []};
    } catch (e) {
        return {active: [], history: []};
    }
}

// Who has the camera: Minerva for its own captures, else the program (or "An app")
export function owner(entry) {
    if (entry.source === 'minerva')
        return 'Minerva';
    const names = (entry.who ?? '').split(', ').filter(Boolean).map(n => APPS[n] ?? n);
    return names.join(', ') || 'An app';
}

// What it is doing: "Learning the face of Mario" for an enrolment, the tool's line for Minerva's other
// captures, "is using the <which> camera" for another app
export function doing(entry) {
    if (entry.source !== 'minerva')
        return `is using the ${entry.label} camera`;
    if (entry.purpose === 'enroll')
        return `Learning the face of ${entry.detail || 'a person'}`;
    if (entry.purpose === 'enroll_pet')
        return `Learning to recognize ${entry.detail || 'a pet'}`;
    return PURPOSE[entry.purpose] ?? 'Minerva is using the camera';
}

const fixed = score => score.toFixed(2);

// "Mario (0.71), unknown (0.31)"; the capture's note (Minerva's words) when it has no face
export function facesText(entry) {
    const faces = entry.faces ?? [];
    if (faces.length)
        return faces.map(f => `${f.name} (${fixed(f.score)})`).join(', ');
    return entry.note ?? '';
}

// HH:MM in the local time of a Unix time in seconds
export function clock(seconds) {
    const d = new Date(seconds * 1000);
    return `${String(d.getHours()).padStart(2, '0')}:${String(d.getMinutes()).padStart(2, '0')}`;
}

// What the sheet's release button says: Minerva's capture lets go of the camera, another app is closed
export function releaseLabel(entry) {
    return entry.source === 'minerva' ? 'Release camera' : `Close ${owner(entry)}`;
}

// The line of a past capture: "22:41  Minerva · Recognizing who is in front of the camera · Mario (0.71)"
export function historyLine(entry) {
    const parts = [owner(entry), entry.source === 'minerva' ? doing(entry) : `${entry.label} camera`];
    const faces = facesText(entry);
    if (faces)
        parts.push(faces);
    return `${clock(entry.start)}  ${parts.join(' · ')}`;
}
