import { Pipe, PipeTransform } from '@angular/core';

@Pipe({
    name: 'diffSuffix',
    pure: true
})
export class DiffSuffixPipe implements PipeTransform {

  private static _this = new DiffSuffixPipe();

  public static transform(value: number): string {
    return this._this.transform(value);
  }

  public transform(value: number): string {
    if (value == null || !Number.isFinite(value) || value < 0) {
      return '0';
    }

    const suffixes = ['', 'K', 'M', 'G', 'T', 'P', 'E', 'Z', 'Y', 'R', 'Q'];

    const power = value > 0
      ? Math.min(suffixes.length - 1, Math.max(0, Math.floor(Math.log10(value) / 3)))
      : 0;
    const scaledValue = value / Math.pow(1000, power);
    const suffix = suffixes[power];
    const space = suffix ? ' ' : '';

    if (power > 0) {
      return scaledValue.toFixed(2) + space + suffix;
    } else {
      return scaledValue.toFixed(0) + space + suffix;
    }
  }
}
