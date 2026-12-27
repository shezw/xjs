// Phase-2 Workload 10: Aster-Style 3-Level DOM Class Hierarchy, super(), Prototype Method IC & instanceof
class Node {
    constructor(id) {
        this.id = id;
        this.dirty = 1;
    }
    area() {
        return 0;
    }
}

class BoxElement extends Node {
    constructor(id, w, h) {
        super(id);
        this.w = w;
        this.h = h;
    }
    area() {
        return this.w * this.h;
    }
    resize(dw, dh) {
        this.w += dw;
        this.h += dh;
    }
}

class CanvasBox extends BoxElement {
    constructor(id, w, h, dpr) {
        super(id, w, h);
        this.dpr = dpr;
    }
    area() {
        return super.area() * this.dpr * this.dpr;
    }
}

const boxes = [];
for (let i = 0; i < 2000; i++) {
    boxes.push(new CanvasBox(i, (i & 31) + 4, (i & 15) + 4, 2));
}
let total = 0;
for (let r = 0; r < 50; r++) {
    for (let i = 0; i < boxes.length; i++) {
        const b = boxes[i];
        b.resize(1, 0);
        total += b.area();
    }
}
const okInst = (boxes[0] instanceof CanvasBox) && (boxes[0] instanceof BoxElement) && (boxes[0] instanceof Node);
console.log(okInst ? total : -1);
