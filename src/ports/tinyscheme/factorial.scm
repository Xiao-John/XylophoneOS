; SPDX-License-Identifier: LicenseRef-MITNC-1.0
(define (factorial n)
  (if (= n 0) 1 (* n (factorial (- n 1)))))

(define arguments (if (defined? '*args*) *args* '()))
(define n (if (null? arguments) 6 (string->number (car arguments))))
(if (and (integer? n) (<= 0 n) (<= n 20))
    (begin
      (display "factorial(") (write n) (display ") = ")
      (write (factorial n)) (newline))
    (error "expected an integer from 0 to 20"))
