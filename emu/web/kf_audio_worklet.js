class KfAudioProcessor extends AudioWorkletProcessor {
  constructor() {
    super();
    this.queue = [];
    this.offset = 0;
    this.port.onmessage = (event) => {
      this.queue.push(event.data);
      if (this.queue.length > 32) this.queue.splice(0, this.queue.length - 32);
    };
  }

  process(_inputs, outputs) {
    const out = outputs[0];
    const left = out[0];
    const right = out[1] || out[0];
    for (let i = 0; i < left.length; i++) {
      let sampleL = 0;
      let sampleR = 0;
      if (this.queue.length) {
        const block = this.queue[0];
        sampleL = block[this.offset] || 0;
        sampleR = block[this.offset + 1] || 0;
        this.offset += 2;
        if (this.offset >= block.length) {
          this.queue.shift();
          this.offset = 0;
        }
      }
      left[i] = sampleL;
      right[i] = sampleR;
    }
    return true;
  }
}

registerProcessor("kf-audio", KfAudioProcessor);
