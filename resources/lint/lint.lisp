;;;; Compiles one file with SBCL and prints its diagnostics, one per line:
;;;;   severity TAB top-level-form-offset TAB path TAB message
;;;; Offsets are characters. The path walks from the top level form to the subform.
;;;; Usage: sbcl --script lint.lisp FILE OUTPUT.fasl

(defpackage :nib-lint (:use :cl))
(in-package :nib-lint)

(defvar *stubs* '() "Packages that only exist in other files of the project.")
(defvar *out* *standard-output*)

(defun clean (string)
  (let ((space nil))
    (with-output-to-string (s)
      (loop for c across string
            do (if (member c '(#\Newline #\Tab #\Space #\Return))
                   (setf space t)
                   (progn (when space (write-char #\Space s) (setf space nil))
                          (write-char c s)))))))

(defun report (severity offset path message)
  (format *out* "~A~C~D~C~{~D~^,~}~C~A~%" severity #\Tab (or offset -1) #\Tab path #\Tab
          (clean message)))

(defun message-of (condition)
  (handler-case (let ((*print-pretty* nil) (*print-length* 8) (*print-level* 4))
                  (princ-to-string condition))
    (error () (string (type-of condition)))))

(defun where ()
  "Offset of the current top level form and the path to the offending subform."
  (let ((context (ignore-errors (sb-c::find-error-context nil))))
    (if context
        (values (ignore-errors (sb-c::compiler-error-context-file-position context))
                (ignore-errors
                 (rest (reverse (sb-c::compiler-error-context-original-source-path context)))))
        (values (ignore-errors
                 (let ((info (sb-c::source-info-file-info sb-c::*source-info*)))
                   (let ((all (sb-c::file-info-positions info)))
                     (when (plusp (length all)) (aref all (1- (length all)))))))
                nil))))

(defvar *text* "")

(defun form-uses-stub-p (offset)
  "True when the top level form at OFFSET mentions a package we had to fake."
  (when (and offset (<= 0 offset (length *text*)))
    (let* ((end (or (search (format nil "~%(") *text* :start2 (min (length *text*) (1+ offset)))
                    (length *text*)))
           (form (subseq *text* offset end)))
      (some (lambda (name) (search (concatenate 'string name ":") form :test #'char-equal))
            *stubs*))))

(defun unreliable-p (condition)
  "Without the other files of a project, names and macros they define look like mistakes."
  (and *stubs*
       (let ((text (message-of condition)))
         (or (search "undefined" text :test #'char-equal)
             (search "illegal function call" text)
             (form-uses-stub-p (where))))))

(defun input-error-place (condition)
  "Offset and message for a syntax error. Offset -3 means a form was never closed."
  (let* ((inner (or (ignore-errors (slot-value condition 'sb-kernel::condition)) condition))
         (text (message-of inner))
         (mark (search "File-Position: " text)))
    (cond ((typep inner 'end-of-file) (values -3 "This form is never closed"))
          (t (values (or (and mark (parse-integer text :start (+ mark 15) :junk-allowed t))
                         (ignore-errors (slot-value condition 'sb-kernel::position))
                         -2)
                     (subseq text 0 (or (search " Line: " text)
                                        (search (format nil "~%~%") text)
                                        (length text))))))))

(defun slurp (file)
  (with-open-file (in file :external-format '(:utf-8 :replacement #\?))
    (let* ((buffer (make-string (file-length in))) (n (read-sequence buffer in)))
      (subseq buffer 0 n))))

(defun name-char-p (c)
  (or (alphanumericp c) (find c "-_.*+/<>=!?%&$")))

(defun defined-packages (text)
  (loop with at = 0
        for hit = (search "(defpackage" text :start2 at :test #'char-equal)
        while hit
        collect (let* ((b (position-if #'name-char-p text :start (min (length text) (+ hit 11))))
                       (e (and b (position-if-not #'name-char-p text :start b))))
                  (setf at (+ hit 11))
                  (if b (string-upcase (subseq text b e)) ""))))

(defun ensure-stub (name)
  (or (find-package name)
      (progn (push name *stubs*) (make-package name :use '(:cl)))))

(defun make-stubs (text)
  "Create stand-ins for packages this file uses but does not define."
  (let ((defined (defined-packages text)) (at 0))
    (flet ((known (name) (or (find-package name) (member name defined :test #'string=))))
      (loop for hit = (search "(in-package" text :start2 at :test #'char-equal)
            while hit
            do (let* ((b (position-if #'name-char-p text :start (min (length text) (+ hit 11))))
                      (e (and b (position-if-not #'name-char-p text :start b)))
                      (name (and b (string-upcase (subseq text b e)))))
                 (when (and name (not (known name))) (ensure-stub name))
                 (setf at (+ hit 11))))
      ;; pkg:symbol and pkg::symbol
      (loop for i from 1 below (length text)
            when (and (char= (char text i) #\:) (name-char-p (char text (1- i))))
              do (let* ((b (position-if-not #'name-char-p text :end i :from-end t))
                        (b (if b (1+ b) 0))
                        (j (position #\: text :start i :test-not #'char=))
                        (e (and j (position-if-not #'name-char-p text :start j)))
                        (package (string-upcase (subseq text b i)))
                        (symbol (and j (string-upcase (subseq text j e)))))
                   (when (and symbol (plusp (length symbol))
                              (alpha-char-p (char package 0))
                              (or (not (known package)) (member package *stubs* :test #'string=)))
                     (let ((p (ensure-stub package)))
                       (export (intern symbol p) p))))))))

(defun lint (file fasl)
  (let ((text (slurp file)))
    (when (search "defsystem" text :test #'char-equal)
      (ignore-errors (require :asdf))
      (let ((user (find-package "ASDF-USER"))) (when user (setf *package* user))))
    (setf *text* text)
    (make-stubs text))
  (when (eq *package* (find-package :nib-lint)) (setf *package* (find-package :cl-user)))
  (let ((*standard-output* (make-broadcast-stream))
        (*error-output* (make-broadcast-stream))
        (*compile-verbose* nil) (*compile-print* nil))
    (flet ((note (severity condition)
             (multiple-value-bind (offset path) (where)
               (report severity offset path (message-of condition)))))
      (handler-bind
          ((sb-c:compiler-error
             (lambda (c)
               (let ((inner (or (ignore-errors (slot-value c 'sb-kernel::condition)) c)))
                 (when (typep inner 'sb-c::input-error-in-compile-file)
                   (multiple-value-bind (offset text) (input-error-place inner)
                     (report "error" offset nil text))
                   (finish-output *out*)
                   (sb-ext:exit :code 0 :abort t))
                 (unless (unreliable-p inner) (note "error" inner)))))
           (sb-ext:compiler-note #'muffle-warning)
           (style-warning
             (lambda (c)
               (unless (unreliable-p c) (note "style" c))
               (muffle-warning c)))
           (warning
             (lambda (c)
               (unless (unreliable-p c) (note "warning" c))
               (muffle-warning c))))
        (handler-case (compile-file file :output-file fasl :external-format :utf-8)
          (error (c)
            (report "error" -2 nil (message-of c))))))))

(let ((args (rest sb-ext:*posix-argv*)))
  (setf args (last args 2))
  (lint (first args) (second args)))
