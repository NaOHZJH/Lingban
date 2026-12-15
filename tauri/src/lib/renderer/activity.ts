// Use monotonic time. Repeated outside polls must not restart the idle timeout.
export class Live2DActivity {
  private inside = true;
  private lastActive = 0;
  private maskStale = false;

  interact(now: number) {
    this.lastActive = now;
  }

  focus(inside: boolean, now: number) {
    if (this.inside !== inside) this.interact(now);
    this.inside = inside;
    return inside && this.maskStale;
  }

  shouldCapture() {
    this.maskStale = !this.inside;
    return this.inside;
  }

  interval(now: number, motionActive: boolean) {
    if (motionActive || this.inside) this.interact(now);
    const idle = now - this.lastActive;
    return idle >= 60_000 ? 100 : idle >= 10_000 ? 1000 / 15 : 50;
  }
}
