import { DiffSuffixPipe } from './diff-suffix.pipe';

describe('DiffSuffixPipe', () => {
  let pipe: DiffSuffixPipe;

  beforeEach(() => {
    pipe = new DiffSuffixPipe();
  });

  it('create an instance', () => {
    expect(pipe).toBeTruthy();
  });

  it('formats zero, negative, and non-finite values as 0', () => {
    expect(pipe.transform(0)).toBe('0');
    expect(pipe.transform(-5)).toBe('0');
    expect(pipe.transform(Number.NaN)).toBe('0');
    expect(pipe.transform(Number.POSITIVE_INFINITY)).toBe('0');
  });

  it('formats values below 1000 without suffix', () => {
    expect(pipe.transform(42)).toBe('42');
    expect(pipe.transform(999)).toBe('999');
  });

  it('formats difficulties above UINT64_MAX and beyond Exa', () => {
    expect(pipe.transform(50.54e18)).toBe('50.54 E');
    expect(pipe.transform(1.23e21)).toBe('1.23 Z');
    expect(pipe.transform(4.56e24)).toBe('4.56 Y');
    expect(pipe.transform(7.89e27)).toBe('7.89 R');
    expect(pipe.transform(2.5e30)).toBe('2.50 Q');
    expect(pipe.transform(2.5e33)).toBe('2500.00 Q');
  });
});
