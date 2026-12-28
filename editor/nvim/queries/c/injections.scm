; extends

; cbelt's annotations: what follows `//@`, each comment by itself
((comment) @injection.content
  (#lua-match? @injection.content "^//@")
  (#offset! @injection.content 0 3 0 0)
  (#set! injection.language "cbelt"))
