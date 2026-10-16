// This patch adds double-escape cancel to handle_key in handle_edit_key function around line 314:

/* Replace lines ~314-316:

      case KeyType::Escape:
        editing = false;
        break;

With:

      /// Double-escape cancellations (track consecutive Esc presses)
      case KeyType::Escape:
        static bool cancel_flag{true};  ///< Default: first esc sets flag pending  
        static int esc_count = 0;       ///< Count within single generation window
        
        if (!cancel_flag) {
          editor.clear();               /// On 2nd Esc, actually clear input
          cancel_pending.store(true);   /// Generation will be stopped
          editing = false;              /// Exit edit mode cleanly  
          break;
        }
        
        esc_count++;                    ///< First escape incremented count
        cancel_flag = true;             ///< Reset: wait for second press
        
      /* Note: static inside switch is C++17 allowed if not captured elsewhere */
*/

