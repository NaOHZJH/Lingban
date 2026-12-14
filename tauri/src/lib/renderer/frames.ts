// 单个播放器共享缓存。淘汰时显式释放 WebKit 图像资源。
export class Frames {
  private cache = new Map<string, ImageBitmap>();
  private pending = new Map<string, Promise<ImageBitmap>>();
  private disposed = false;

  get(path: string): Promise<ImageBitmap> {
    const image = this.cache.get(path);
    if (image) {
      this.cache.delete(path);
      this.cache.set(path, image);
      return Promise.resolve(image);
    }
    const loading = this.pending.get(path);
    if (loading) return loading;
    const task = this.load(path).finally(() => this.pending.delete(path));
    this.pending.set(path, task);
    return task;
  }

  private async load(path: string) {
    const response = await fetch(path);
    if (!response.ok) throw Error(path);
    const image = await createImageBitmap(await response.blob());
    if (this.disposed) {
      image.close();
      throw Error("播放器已释放");
    }
    if (this.cache.size >= 32) {
      const [key, old] = this.cache.entries().next().value!;
      this.cache.delete(key);
      old.close();
    }
    this.cache.set(path, image);
    return image;
  }

  close() {
    this.disposed = true;
    for (const image of this.cache.values()) image.close();
    this.cache.clear();
  }
}
