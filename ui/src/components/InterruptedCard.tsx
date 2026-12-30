import type { InterruptedDrawing } from '../types'
import { Button } from './Button'

interface Props {
  interrupted: InterruptedDrawing
  onResume: () => void
  onDiscard: () => void
}

/** Offers to carry on with a drawing that was cut short when Mural lost power */
export function InterruptedCard({ interrupted, onResume, onDiscard }: Props) {
  return (
    <div className="rounded-xl border border-yellow-600 bg-yellow-950/30 p-4 space-y-3">
      <p className="text-sm text-gray-200">
        A drawing was interrupted at {interrupted.progress}%. Mural can carry on where it stopped, as long as the
        hangers are still in the same place.
      </p>
      <div className="flex gap-3">
        <Button onClick={onResume}>Resume drawing</Button>
        <Button variant="secondary" onClick={onDiscard}>
          Discard
        </Button>
      </div>
    </div>
  )
}
