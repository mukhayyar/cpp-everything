export function hasAt(text: string): boolean {
  return text.includes('@')
}

export function mean(values: number[]): number {
  if (values.length === 0) throw new RangeError('empty')
  let total = 0
  for (const v of values) total += v
  return total / values.length
}
